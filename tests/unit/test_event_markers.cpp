// v1.1c: event markers on a time series (src/data/charts/EventMarkers): the as-of join is checked
// event by event against an independent binary search.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <map>

#include "data/charts/EventMarkers.h"
#include "support/TestUtil.h"

using namespace eda;
using namespace eda::data;
using namespace eda::data::charts;

namespace {

void run(test::DbFixture& f, const std::string& sql) {
    const Status st = executeStatement(f.conn, sql);
    ASSERT_TRUE(st.isOk()) << st.toString();
}

EventSpec spec(double tolerance) {
    EventSpec s;
    s.relation = "e";
    s.time = "started";
    s.end = "ended";
    s.label = "what";
    s.entity = "unit";
    s.tolerance = tolerance;
    return s;
}

}  // namespace

TEST(EventMarkers, JoinsTheLastRowOfTheSameGroupWithinTheTolerance) {
    auto f = test::openMemoryDb();
    // group a: seconds 0, 10, ... 90; group b: seconds 5, 15, ... 95
    run(f, "CREATE TABLE s AS SELECT make_timestamp(CAST(i * 10 * 1000000 AS BIGINT)) AS ts, 'a' AS machine, i::DOUBLE AS v FROM range(10) r(i) "
           "UNION ALL SELECT make_timestamp(CAST((i * 10 + 5) * 1000000 AS BIGINT)), 'b', 100.0 + i FROM range(10) r(i)");
    run(f, "CREATE TABLE e(started TIMESTAMP, ended TIMESTAMP, what VARCHAR, unit VARCHAR)");
    run(f, "INSERT INTO e VALUES ('1970-01-01 00:00:20', '1970-01-01 00:00:40', 'exact', 'a'), ('1970-01-01 00:00:24', NULL, 'between', 'b'), "
           "('1970-01-01 00:00:03', NULL, 'before b', 'b'), ('1970-01-01 00:02:00', '1970-01-01 00:01:00', 'too late', 'a'), "
           "('1970-01-01 00:00:50', NULL, 'other', 'c'), ('1970-01-01 00:00:51', NULL, NULL, NULL), (NULL, NULL, 'no time', 'a'), "
           "('infinity', NULL, 'inf', 'a')");
    auto m = buildEventMatches(f.conn, spec(10), "s", "ts", "machine", {"v"});
    ASSERT_TRUE(m.isOk()) << m.status().toString();
    auto all = eventMarkers(f.conn, *m, -100, 1000, 50);
    ASSERT_TRUE(all.isOk()) << all.status().toString();
    ASSERT_EQ(all->markers.size(), 6u) << "events without a usable time are left out";
    EXPECT_FALSE(all->grouped);
    EXPECT_EQ(all->events, 6u);
    EXPECT_EQ(all->matched, 2u);
    std::map<std::string, EventMarker> by;
    for (const auto& x : all->markers) by[x.label] = x;
    EXPECT_EQ(by["exact"].rowTime, 20);
    EXPECT_EQ(by["exact"].values, std::vector<double>{2});
    EXPECT_EQ(by["exact"].end, 40);
    EXPECT_EQ(by["between"].rowTime, 15) << "never the next row (25), never a row of group a (20)";
    EXPECT_EQ(by["between"].values, std::vector<double>{101});
    EXPECT_TRUE(std::isnan(by["between"].end));
    EXPECT_EQ(by["before b"].matched, 0u);
    EXPECT_EQ(by["too late"].matched, 0u);
    EXPECT_TRUE(std::isnan(by["too late"].values.at(0)));
    EXPECT_TRUE(std::isnan(by["too late"].end)) << "an end before the start is ignored";
    EXPECT_EQ(by["other"].matched, 0u);
    EXPECT_EQ(by[""].matched, 0u);

    // without a limit the late event finds the last row; one shown group leaves out the others' events
    Filter onlyA;
    onlyA.entityColumn = "machine";
    onlyA.entityValue = "a";
    auto a = buildEventMatches(f.conn, spec(0), "s", "ts", "machine", {"v"}, onlyA);
    ASSERT_TRUE(a.isOk()) << a.status().toString();
    auto shown = eventMarkers(f.conn, *a, -100, 1000, 50);
    ASSERT_TRUE(shown.isOk());
    ASSERT_EQ(shown->markers.size(), 2u);
    EXPECT_EQ(shown->markers[1].rowTime, 90);

    // a window shows the events that overlap it, also when they started before it
    auto window = eventMarkers(f.conn, *a, 30, 35, 50);
    ASSERT_TRUE(window.isOk());
    ASSERT_EQ(window->markers.size(), 1u);
    EXPECT_EQ(window->markers[0].label, "exact");
}

TEST(EventMarkers, WithoutAGroupEqualTimesGiveTheMean) {
    auto f = test::openMemoryDb();
    run(f, "CREATE TABLE s AS SELECT TIMESTAMP '2024-01-01' AS ts, x::DOUBLE AS v, 'x' || x AS machine FROM (VALUES (1), (2), (6)) r(x) "
           "UNION ALL SELECT TIMESTAMP '2024-01-01', 'nan'::DOUBLE, 'y'");
    run(f, "CREATE TABLE e AS SELECT DATE '2024-01-01' AS started, 'day' AS what");
    EventSpec s;
    s.relation = "e";
    s.time = "started";
    auto m = buildEventMatches(f.conn, s, "s", "ts", "machine", {"v"});
    ASSERT_TRUE(m.isOk()) << m.status().toString();
    auto r = eventMarkers(f.conn, *m, 0, 4e9, 10);
    ASSERT_TRUE(r.isOk());
    ASSERT_EQ(r->markers.size(), 1u) << "equal times never repeat an event";
    EXPECT_EQ(r->markers[0].values, std::vector<double>{3});
    // no series shown: the events and their match are still there
    auto bare = buildEventMatches(f.conn, s, "s", "ts", "", {});
    ASSERT_TRUE(bare.isOk()) << bare.status().toString();
    auto br = eventMarkers(f.conn, *bare, 0, 4e9, 10);
    ASSERT_TRUE(br.isOk());
    EXPECT_EQ(br->matched, 1u);

    EXPECT_FALSE(buildEventMatches(f.conn, EventSpec{}, "s", "ts", "", {}).isOk());
    s.tolerance = -1;
    EXPECT_FALSE(buildEventMatches(f.conn, s, "s", "ts", "", {}).isOk());
}

TEST(EventMarkers, MatchesABinarySearchAndGroupsManyEvents) {
    auto f = test::openMemoryDb();
    // three groups with irregular steps; row times are whole seconds, v is the row's own time
    run(f, "CREATE TABLE s AS SELECT make_timestamp(t * 1000000) AS ts, machine, t::DOUBLE AS v FROM (SELECT DISTINCT "
           "CAST(hash(i) % 500000 AS BIGINT) AS t, 'm' || (i % 3) AS machine FROM range(6000) r(i))");
    run(f, "CREATE TABLE e AS SELECT make_timestamp(CAST(hash(i + 77777) % 500000 AS BIGINT) * 1000000) AS started, NULL::TIMESTAMP AS ended, "
           "i::VARCHAR AS what, 'm' || (i % 4) AS unit FROM range(2000) r(i)");
    // the reference reads the series through the chart query, one bucket per second
    std::map<std::string, std::vector<double>> times;
    for (const std::string g : {"m0", "m1", "m2"}) {
        Filter one;
        one.entityColumn = "machine";
        one.entityValue = g;
        auto ts = timeSeries(f.conn, "s", "ts", {"v"}, 0, 500000, 500000, one);
        ASSERT_TRUE(ts.isOk()) << ts.status().toString();
        times[g] = ts->series.at(0).mean;
        ASSERT_TRUE(std::is_sorted(times[g].begin(), times[g].end()));
        ASSERT_GT(times[g].size(), 1500u);
    }
    const double tolerance = 120;
    auto m = buildEventMatches(f.conn, spec(tolerance), "s", "ts", "machine", {"v"});
    ASSERT_TRUE(m.isOk()) << m.status().toString();
    auto all = eventMarkers(f.conn, *m, 0, 500000, 5000);
    ASSERT_TRUE(all.isOk());
    ASSERT_EQ(all->markers.size(), 2000u);
    std::uint64_t matched = 0;
    for (const auto& x : all->markers) {
        const auto& t = times[x.entity];  // empty for m3, which the series does not have
        const auto it = std::upper_bound(t.begin(), t.end(), x.t);
        const bool hit = it != t.begin() && x.t - *(it - 1) <= tolerance;
        ASSERT_EQ(x.matched, hit ? 1u : 0u) << x.label;
        if (!hit) continue;
        ++matched;
        ASSERT_EQ(x.rowTime, *(it - 1)) << x.label;
        ASSERT_EQ(x.values.at(0), *(it - 1)) << x.label;
    }
    EXPECT_GT(matched, 100u);
    EXPECT_LT(matched, 1500u) << "the tolerance and the unknown group leave events without a row";
    EXPECT_EQ(all->matched, matched);

    auto few = eventMarkers(f.conn, *m, 0, 500000, 40);
    ASSERT_TRUE(few.isOk()) << few.status().toString();
    EXPECT_TRUE(few->grouped);
    EXPECT_LE(few->markers.size(), 40u);
    std::uint64_t n = 0, hits = 0;
    for (const auto& x : few->markers) {
        n += x.count;
        hits += x.matched;
    }
    EXPECT_EQ(n, 2000u) << "every event is in exactly one bucket";
    EXPECT_EQ(hits, matched);
}
