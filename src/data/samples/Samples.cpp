#include "data/samples/Samples.h"

#include <algorithm>

namespace eda::data::samples {

namespace {

// A repeatable number in [0, 1) from the row number `i` and a tag.
std::string u(int tag, std::uint64_t seed = 42) {
    return "(CAST(hash(i, " + std::to_string(tag) + ", " + std::to_string(seed) + ") % 1000000 AS DOUBLE) / 1000000)";
}
// One of the given SQL values, equally likely.
std::string pick(const std::string& list, int size, int tag) {
    return "([" + list + "])[1 + CAST(floor(" + u(tag) + " * " + std::to_string(size) + ") AS INTEGER)]";
}

// 2,000 customers + 6 repeated rows. Known problems: spellings of region, N/A texts, missing and
// -999 ages, a skewed income, spend in two currencies, text among the discounts, one country, rare
// leavers, and cancel_form, which is only known after a customer left.
std::string customersSql() {
    const std::string base =
        "SELECT 100001 + i AS customer_id, "
        "DATE '2022-01-01' + CAST(floor(" + u(1) + " * 900) AS INTEGER) AS signup_date, "
        "CASE WHEN i % 37 = 0 THEN 'north ' WHEN i % 41 = 0 THEN 'NORTH' ELSE " + pick("'North', 'South', 'East', 'West'", 4, 2) + " END AS region, "
        "'Exampleland' AS country, "
        "CASE WHEN i % 97 = 5 THEN 'N/A' ELSE " + pick("'basic', 'basic', 'plus', 'premium'", 4, 3) + " END AS plan, "
        "CASE WHEN " + u(4) + " < 0.06 THEN NULL WHEN i % 331 = 7 THEN -999 ELSE CAST(18 + floor(" + u(5) + " * 60) AS INTEGER) END AS age, "
        "CASE WHEN " + u(6) + " < 0.02 THEN NULL ELSE round(18000 + exp(9 + 4 * power(" + u(7) + ", 6)), 0) END AS income, "
        "round(20 + 60 * " + u(8) + " + 40 * " + u(9) + ", 2) AS monthly_spend_eur, "
        "CAST(floor(" + u(10) + " * 30) AS INTEGER) AS visits, "
        "CASE WHEN i % 45 = 11 THEN 'ask sales' ELSE CAST(5 * CAST(floor(" + u(11) + " * 5) AS INTEGER) AS VARCHAR) END AS discount, "
        "CAST(1 + floor(" + u(12) + " * 5) AS INTEGER) AS satisfaction, "
        "i, CASE WHEN " + u(13) + " < 0.07 THEN 'left' ELSE 'stayed' END AS outcome FROM range(2000) r(i)";
    const std::string full =
        "SELECT customer_id, signup_date, region, country, plan, age, income, monthly_spend_eur, "
        "round(monthly_spend_eur * 1.1, 2) AS monthly_spend_usd, "
        "CASE WHEN outcome = 'left' THEN greatest(0, visits - 12) ELSE visits END AS visits, discount, "
        "CASE WHEN outcome = 'left' THEN greatest(1, satisfaction - 2) ELSE satisfaction END AS satisfaction, "
        "CASE WHEN outcome = 'left' THEN 'received' ELSE 'none' END AS cancel_form, outcome, i FROM (" + base + ")";
    return "SELECT * EXCLUDE (i, copy) FROM (SELECT *, 0 AS copy FROM (" + full + ") UNION ALL SELECT *, 1 AS copy FROM (" + full +
           ") WHERE i IN (120, 480, 777, 1200, 1500, 1999)) ORDER BY customer_id, copy";
}

// 420 support tickets + 3 repeated rows. Known problems: spellings of channel, empty and N/A messages.
std::string ticketsSql() {
    // five topics; the sentences of a topic differ, so grouping by meaning finds them
    const std::string product = pick("'lamp', 'chair', 'desk', 'kettle', 'backpack', 'printer'", 6, 1);
    const std::string opening = pick("'Hello, ', 'Hi, ', '', 'Good morning, ', 'Please help: '", 5, 2);
    const std::string closing = pick("' Thank you.', '', ' Please reply soon.', ' Kind regards.'", 4, 3);
    const auto topic = [&](const std::string& a, const std::string& b, const std::string& c) { return pick(a + ", " + b + ", " + c, 3, 4); };
    const std::string p = "' || product || '";
    const std::string text =
        "CASE i % 5 "
        "WHEN 0 THEN " + topic("'my parcel with the " + p + " has not arrived and the delivery is late.'",
                               "'the delivery of my " + p + " is delayed. Where is the parcel?'",
                               "'the courier did not deliver my " + p + ". When will the parcel arrive?'") +
        " WHEN 1 THEN " + topic("'I cannot log in to my account because the password is rejected.'",
                                "'the password reset link for my account does not work.'",
                                "'my account is locked after I entered the wrong password.'") +
        " WHEN 2 THEN " + topic("'the invoice for my " + p + " shows the wrong amount.'",
                                "'I was charged twice for the " + p + ". Please correct the invoice.'",
                                "'the payment for the " + p + " is missing on my invoice.'") +
        " WHEN 3 THEN " + topic("'the app crashes when I open the page of the " + p + ".'",
                                "'the app freezes and shows an error on the screen.'",
                                "'since the last update the app closes with an error message.'") +
        " ELSE " + topic("'I want to return the " + p + " and get a refund.'",
                         "'how can I send back the " + p + "? I would like a refund.'",
                         "'the " + p + " is broken. I want to return it for a refund.'") +
        " END";
    const std::string base =
        "SELECT i, 5001 + i AS ticket_id, TIMESTAMP '2024-03-01 08:00:00' + INTERVAL 1 SECOND * CAST(i * 5400 + floor(" + u(5) + " * 5000) AS BIGINT) AS created, "
        "CASE WHEN i % 23 = 3 THEN 'E-Mail' WHEN i % 29 = 4 THEN 'e mail' ELSE " + pick("'e-mail', 'chat', 'phone'", 3, 6) + " END AS channel, " +
        pick("'low', 'normal', 'normal', 'high'", 4, 7) + " AS priority, " + product + " AS product, " + opening + " AS opening, " + closing + " AS closing "
        "FROM range(420) r(i)";
    const std::string full = "SELECT i, ticket_id, created, channel, priority, CASE WHEN i % 71 = 10 THEN NULL WHEN i % 83 = 12 THEN 'N/A' "
                             "ELSE opening || (" + text + ") || closing END AS message FROM (" + base + ")";
    return "SELECT * EXCLUDE (i, copy) FROM (SELECT *, 0 AS copy FROM (" + full + ") UNION ALL SELECT *, 1 AS copy FROM (" + full +
           ") WHERE i IN (50, 200, 350)) ORDER BY ticket_id, copy";
}

}  // namespace

const std::vector<Sample>& allSamples() {
    static const std::vector<Sample> all = {Sample::Customers, Sample::Sensors, Sample::Tickets};
    return all;
}

const char* fileStem(Sample s) {
    switch (s) {
        case Sample::Customers: return "sample_customers";
        case Sample::Sensors: return "sample_sensors";
        case Sample::Tickets: return "sample_tickets";
    }
    return "";
}

std::uint64_t rowCount(Sample s) {
    switch (s) {
        case Sample::Customers: return 2006;
        case Sample::Sensors: return 36261;  // 36,288 - 31 (gap) + 4 (repeated rows)
        case Sample::Tickets: return 423;
    }
    return 0;
}

// One row per machine every 10 minutes, with the angle of the machine's rotary table (for the rose chart). The flow follows the pressure; every machine has its own
// level. Known problems (m = machine from 0, k = time step): -999 temperatures (m0), a pressure
// sensor that is stuck while the flow changes (m1), a gap (m2), repeated rows (m3), missing
// vibration (m4), and two weeks in which the flow of m5 does not follow the others.
std::string sensorSql(const SensorSpec& spec) {
    const std::string n = std::to_string(std::max<std::uint32_t>(1, spec.machines));
    const std::string base = "SELECT i, CAST(i // " + n + " AS BIGINT) AS k, CAST(i % " + n + " AS BIGINT) AS m, "
                             "6 + 2 * sin((i // " + n + ") / 70.0) + sin((i // " + n + ") / 11.0) + 0.4 * (" + u(1, spec.seed) + " - 0.5) AS p "
                             "FROM range(" + std::to_string(spec.rows) + ") r(i)";
    const std::string rows =
        "SELECT TIMESTAMP '2024-01-01 00:00:00' + INTERVAL 10 MINUTE * k AS ts, 'Machine ' || lpad(CAST(m + 1 AS VARCHAR), CAST(greatest(2, length(CAST(m + 1 AS VARCHAR))) AS INTEGER), '0') AS machine, "
        "CASE WHEN m = 1 AND k BETWEEN 800 AND 830 THEN 7.5 ELSE round(p + 0.1 * least(m, 10), 3) END AS pressure_bar, "
        "round(CASE WHEN m = 5 AND k BETWEEN 3024 AND 5039 THEN 100 + 150 * " + u(2, spec.seed) + " ELSE 40 + 20 * p + 3 * least(m, 20) + 6 * (" +
        u(3, spec.seed) + " - 0.5) END, 2) AS flow_l_min, "
        "CASE WHEN m = 0 AND k BETWEEN 200 AND 205 THEN -999 ELSE round(45 + 1.5 * p + 6 * sin(k / 144.0 * 2 * pi()) + " + u(4, spec.seed) + ", 2) END AS temperature_c, "
        "CASE WHEN m = 4 AND k BETWEEN 1500 AND 1800 THEN NULL ELSE round(1.5 + 0.2 * p + " + u(5, spec.seed) + ", 3) END AS vibration_mm_s, "
        "CAST((k * 15 + m * 45) % 360 AS DOUBLE) AS table_angle_deg, "
        "CASE WHEN k % 1008 < 6 THEN 'service' WHEN " + u(6, spec.seed) + " < 0.04 THEN 'idle' ELSE 'running' END AS state, k, m FROM (" + base +
        ") WHERE NOT (m = 2 AND k BETWEEN 2000 AND 2030)";
    return "SELECT * EXCLUDE (k, m, copy) FROM (SELECT r.*, c.copy FROM (" + rows +
           ") r, (VALUES (0), (1)) c(copy) WHERE c.copy = 0 OR (r.m = 3 AND r.k BETWEEN 2500 AND 2503)) ORDER BY k, m, copy";
}

std::string sampleSql(Sample s) {
    switch (s) {
        case Sample::Customers: return customersSql();
        case Sample::Sensors: return sensorSql({});
        case Sample::Tickets: return ticketsSql();
    }
    return {};
}

Status writeFile(const std::string& select, const std::filesystem::path& file, const DatabaseConfig& engine, const ExecuteOptions& exec) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    DatabaseConfig cfg = engine;
    cfg.path.clear();  // in memory; large results spill into tempDirectory
    cfg.tempDirectory = file.parent_path() / ".sample_tmp";
    Status st = Status::ok();
    {
        auto db = Database::open(cfg);
        if (!db) return db.status();
        auto conn = Connection::connect(*db);
        if (!conn) return conn.status();
        const bool csv = file.extension() == ".csv";
        st = executeStatement(*conn, "COPY (" + select + ") TO " + sqlPath(file) + (csv ? " (FORMAT CSV, HEADER)" : " (FORMAT PARQUET)"), exec);
    }
    std::filesystem::remove_all(cfg.tempDirectory, ec);  // our own folder
    return st;
}

}  // namespace eda::data::samples
