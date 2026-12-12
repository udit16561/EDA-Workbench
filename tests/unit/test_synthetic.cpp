// Unit tests: deterministic synthetic SCADA fixtures.
#include <gtest/gtest.h>

#include "data/synthetic/SyntheticScada.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
namespace syn = eda::data::synthetic;

TEST(Synthetic, UniformIsInOpenIntervalAndDeterministic) {
    for (std::uint64_t r = 0; r < 10000; ++r) {
        const double u = syn::uniform01(42, r, 3);
        ASSERT_GT(u, 0.0);
        ASSERT_LT(u, 1.0);
        ASSERT_EQ(u, syn::uniform01(42, r, 3));
    }
    EXPECT_NE(syn::uniform01(42, 1, 3), syn::uniform01(43, 1, 3));
}

TEST(Synthetic, GenerationIsDeterministicAndShapedAsSpecified) {
    syn::ScadaSpec spec;
    spec.rows = 20000;
    spec.turbines = 10;
    auto a = test::openMemoryDb();
    auto b = test::openMemoryDb(1);  // different thread count must not matter
    ASSERT_TRUE(syn::generateAll(a.conn, spec).isOk());
    ASSERT_TRUE(syn::generateAll(b.conn, spec, "p_").isOk());
    auto ca = syn::scadaChecksum(a.conn, "scada");
    auto cb = syn::scadaChecksum(b.conn, "p_scada");
    ASSERT_TRUE(ca.isOk() && cb.isOk());
    EXPECT_EQ(*ca, *cb) << syn::toString(*ca) << " vs " << syn::toString(*cb);
    EXPECT_EQ(ca->rows, 20000);

    // ~1% NULL power, deterministic.
    const double nullFrac = 1.0 - double(ca->nonNullPower) / double(ca->rows);
    EXPECT_GT(nullFrac, 0.005);
    EXPECT_LT(nullFrac, 0.02);

    // Time-major layout: 10 turbines share each 10-minute timestamp.
    EXPECT_EQ(*queryInt64(a.conn, "SELECT count(DISTINCT ts) FROM scada"), 2000);
    EXPECT_EQ(*queryInt64(a.conn, "SELECT max(c) FROM (SELECT count(*) c FROM scada GROUP BY ts)"), 10);
    EXPECT_EQ(*queryInt64(a.conn, "SELECT count(*) FROM scada WHERE wind_speed < 0 OR wind_speed > 35"), 0);

    // scada_temps: ~2% of keys deterministically missing, no duplicates.
    const auto temps = *queryInt64(a.conn, "SELECT count(*) FROM scada_temps");
    EXPECT_GT(temps, 20000 * 0.97);
    EXPECT_LT(temps, 20000 * 0.99);
    EXPECT_EQ(*queryInt64(a.conn, "SELECT count(*) - count(DISTINCT (ts, turbine_id)) FROM scada_temps"), 0);

    // met_mast: strictly increasing irregular timestamps 1..240 s before their 10-min slot.
    EXPECT_EQ(*queryInt64(a.conn,
        "SELECT count(*) FROM (SELECT mast_ts - lag(mast_ts) OVER (ORDER BY mast_ts) d FROM met_mast) WHERE d <= INTERVAL 0 SECOND"), 0);
    EXPECT_EQ(*queryInt64(a.conn,
        "SELECT count(*) FROM met_mast WHERE abs(epoch(mast_ts) - round(epoch(mast_ts) / 600) * 600) > 240"), 0);
    EXPECT_EQ(*queryInt64(a.conn,
        "SELECT count(*) FROM met_mast WHERE epoch(mast_ts) >= round(epoch(mast_ts) / 600) * 600"), 0)
        << "a mast reading at or after its slot would break the backward as-of join contract";
    EXPECT_EQ(*queryInt64(a.conn, "SELECT count(*) FROM turbines"), 10);
}

TEST(Synthetic, DifferentSeedsDiffer) {
    syn::ScadaSpec s1, s2;
    s1.rows = s2.rows = 5000;
    s2.seed = 7;
    auto a = test::openMemoryDb();
    ASSERT_TRUE(syn::generateAll(a.conn, s1, "a_").isOk());
    ASSERT_TRUE(syn::generateAll(a.conn, s2, "b_").isOk());
    EXPECT_NE(*syn::scadaChecksum(a.conn, "a_scada"), *syn::scadaChecksum(a.conn, "b_scada"));
}

TEST(Synthetic, CancellationStopsGeneration) {
    syn::ScadaSpec spec;
    spec.rows = 50'000'000;
    auto a = test::openMemoryDb();
    CancellationToken token;
    ExecuteOptions opts;
    opts.token = &token;
    opts.progress = [&](const ProgressUpdate& p) {
        if (p.rowsProcessed > 100000) token.requestCancel();
    };
    EXPECT_TRUE(syn::generateAll(a.conn, spec, "", opts).isCancelled());
}

TEST(Synthetic, FixtureFilesRoundTripLosslessly) {
    test::TempDir dir("fix");
    syn::ScadaSpec spec;
    spec.rows = 30000;
    auto files = syn::generateFixtureFiles(spec, dir.path(), "t");
    ASSERT_TRUE(files.isOk()) << files.status().toString();
    for (const auto& p : {files->scadaCsv, files->scadaParquet, files->tempsParquet, files->mastParquet, files->mastCsv,
                          files->turbinesCsv})
        EXPECT_TRUE(std::filesystem::exists(p)) << p;
    EXPECT_FALSE(std::filesystem::exists(dir / ".gen_t.duckdb"));  // scratch database removed

    auto f = test::openMemoryDb();
    auto csv = syn::scadaChecksum(f.conn, "read_csv(" + sqlPath(files->scadaCsv) + ")");
    auto pq = syn::scadaChecksum(f.conn, "read_parquet(" + sqlPath(files->scadaParquet) + ")");
    ASSERT_TRUE(csv.isOk() && pq.isOk()) << csv.status().toString() << pq.status().toString();
    EXPECT_EQ(*csv, *pq);
    EXPECT_EQ(csv->rows, 30000);
}
