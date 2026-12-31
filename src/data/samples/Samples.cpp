#include "data/samples/Samples.h"

#include <algorithm>
#include <cstdio>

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

// ---- v1.5 L2: the analyst's samples (clean, with planted effects) ----

// About N(0, 1): four uniforms (Irwin-Hall), repeatable like u().
std::string nrm(int tag) { return "((" + u(tag) + " + " + u(tag + 100) + " + " + u(tag + 200) + " + " + u(tag + 300) + " - 2) * 1.7320508)"; }

std::string retailSql() {
    const std::string day = "CASE WHEN " + u(2) + " < 0.15 THEN 335 + CAST(floor(" + u(3) + " * 31) AS INTEGER) ELSE CAST(floor(" + u(1) + " * 366) AS INTEGER) END";
    const std::string base =
        "SELECT i, 700001 + i AS order_id, DATE '2024-01-01' + (" + day + ") AS order_date, " + day + " AS d, " +
        pick("'Store A', 'Store B', 'Store C', 'Store C', 'Store D', 'Store E', 'Store F', 'Store G', 'Store H'", 9, 4) + " AS store, " +
        pick("'Electronics', 'Electronics', 'Home', 'Clothing', 'Clothing', 'Toys', 'Grocery', 'Grocery', 'Grocery', 'Sports'", 10, 5) + " AS product_category, " +
        "CAST(5 * floor(" + u(8) + " * 5) AS INTEGER) AS discount_pct, CAST(18 + floor(" + u(10) + " * 60) AS INTEGER) AS customer_age FROM range(6000) r(i)";
    const std::string priced =
        "SELECT *, CASE WHEN store IN ('Store A', 'Store B') THEN 'North' WHEN store IN ('Store C', 'Store D') THEN 'South' WHEN store IN ('Store E', 'Store F') THEN 'East' ELSE 'West' END AS region, "
        "CASE WHEN " + u(6) + " < 0.25 + 0.3 * d / 366.0 THEN 'online' ELSE 'in-store' END AS channel, "
        "round(CASE product_category WHEN 'Electronics' THEN 250 WHEN 'Home' THEN 60 WHEN 'Clothing' THEN 35 WHEN 'Toys' THEN 25 WHEN 'Grocery' THEN 6 ELSE 45 END * (0.7 + 0.6 * " + u(7) + "), 2) AS unit_price_eur, "
        "CAST(1 + floor(discount_pct / 5 * 0.8 + " + u(9) + " * 3) + CASE WHEN product_category = 'Grocery' THEN 3 ELSE 0 END AS INTEGER) AS units FROM (" + base + ")";
    return "SELECT order_id, order_date, store, region, channel, product_category, units, unit_price_eur, discount_pct, "
           "round(units * unit_price_eur * (1 - discount_pct / 100.0), 2) AS revenue_eur, customer_age FROM (" + priced + ") ORDER BY order_date, order_id";
}

std::string subscriptionsSql() {
    const std::string base =
        "SELECT i, 'C' || lpad(CAST(i + 1 AS VARCHAR), 5, '0') AS customer_id, DATE '2022-01-01' + CAST(floor(" + u(1) + " * 1000) AS INTEGER) AS signup_date, " +
        pick("'basic', 'basic', 'basic', 'plus', 'plus', 'premium'", 6, 2) + " AS plan, " + pick("'North', 'South', 'East', 'West'", 4, 3) + " AS region, "
        "CASE WHEN " + u(4) + " < 0.6 THEN 1 ELSE 0 END AS uses_mobile_app, CAST(floor(-ln(1 - " + u(5) + ") * 2) AS INTEGER) AS support_tickets FROM range(3000) r(i)";
    const std::string scored =
        "SELECT *, 1 / (1 + exp(-(-2.2 + 0.45 * support_tickets + CASE plan WHEN 'basic' THEN 0.6 WHEN 'premium' THEN -0.6 ELSE 0 END - 0.5 * uses_mobile_app))) AS p FROM (" + base + ")";
    // the time a customer would churn (premium later) and the observation window (one for everyone, so the censoring is fair)
    const std::string times =
        "SELECT *, CASE WHEN " + u(6) + " < p THEN CAST(1 + floor(" + u(7) + " * 24 * CASE WHEN plan = 'premium' THEN 1.6 ELSE 1 END) AS INTEGER) END AS t_churn, "
        "CAST(1 + floor(" + u(9) + " * 48) AS INTEGER) AS obs_window FROM (" + scored + ")";
    const std::string churn = "SELECT *, CASE WHEN t_churn <= obs_window THEN 'yes' ELSE 'no' END AS churned FROM (" + times + ")";
    return "SELECT customer_id, signup_date, plan, CASE plan WHEN 'basic' THEN 9.99 WHEN 'plus' THEN 19.99 ELSE 39.99 END AS monthly_fee_eur, region, uses_mobile_app, support_tickets, "
           "CASE WHEN churned = 'yes' THEN t_churn ELSE obs_window END AS tenure_months, "
           "CASE WHEN churned = 'yes' AND " + u(8) + " < 0.95 THEN 1 ELSE 0 END AS refund_issued, churned FROM (" + churn + ") ORDER BY customer_id";
}

std::string machineFailuresSql() {
    const auto um = [](int tag) { return "(CAST(hash(m, " + std::to_string(tag) + ", 42) % 1000000 AS DOUBLE) / 1000000)"; };
    const std::string base =
        "SELECT i, CAST(i % 40 AS INTEGER) AS m, CAST(i // 40 AS INTEGER) AS k, CAST(i % 40 AS INTEGER) % 4 AS ln FROM range(4800) r(i)";
    const std::string fail =
        "SELECT *, CASE WHEN " + um(1) + " < CASE WHEN ln = 2 THEN 0.85 ELSE 0.35 END THEN 20 + CAST(floor(" + um(2) + " * 95) AS INTEGER) END AS fd FROM (" + base + ")";
    return "SELECT 'M' || lpad(CAST(m + 1 AS VARCHAR), 2, '0') AS machine_id, 'Line ' || CAST(ln + 1 AS VARCHAR) AS line, DATE '2024-03-01' + k AS day, "
           "round(50 + 30 * " + u(1) + ", 1) AS load_pct, round(60 + 3 * " + nrm(2) + " + 0.05 * (50 + 30 * " + u(1) + "), 2) AS temperature_c, "
           "round(5 + 0.5 * " + nrm(3) + ", 3) AS pressure_bar, "
           "round(2 + 0.5 * " + nrm(4) + " + CASE WHEN fd IS NOT NULL AND k > fd - 10 THEN 0.35 * (k - (fd - 10)) ELSE 0 END, 3) AS vibration_mm_s, "
           "CASE WHEN k = fd THEN 1 ELSE 0 END AS failed FROM (" + fail + ") WHERE fd IS NULL OR k <= fd ORDER BY k, m";
}

std::string labSql() {
    const std::string base =
        "SELECT i, 'S' || lpad(CAST(i + 1 AS VARCHAR), 4, '0') AS sample_id, 'B' || CAST(1 + i // 120 AS VARCHAR) AS batch, "
        "CASE i % 3 WHEN 0 THEN 'control' WHEN 1 THEN 'additive_A' ELSE 'additive_B' END AS treatment, CAST(1 + (i // 3) % 4 AS INTEGER) AS replicate, "
        "'Operator ' || CAST(1 + CAST(floor(" + u(1) + " * 3) AS INTEGER) AS VARCHAR) AS operator, CAST(20 + 5 * floor(" + u(2) + " * 5) AS INTEGER) AS temperature_c, "
        "round(50 + 100 * " + u(3) + ", 1) AS concentration_ppm FROM range(480) r(i)";
    return "SELECT sample_id, batch, treatment, replicate, operator, temperature_c, concentration_ppm, "
           "round(60 + CASE WHEN treatment = 'additive_A' THEN 5 ELSE 0 END + 0.25 * (temperature_c - 30) + 0.03 * (concentration_ppm - 100) + "
           "CASE WHEN batch = 'B3' THEN -4 ELSE 0 END + 3 * " + nrm(4) + ", 2) AS yield_pct FROM (" + base + ") ORDER BY sample_id";
}

std::string studentsSql() {
    const std::string base =
        "SELECT i, 'ST' || lpad(CAST(i + 1 AS VARCHAR), 5, '0') AS student_id, CAST(1 + i % 6 AS INTEGER) AS s FROM range(1500) r(i)";
    const std::string eff = "([0, -8, 3, -4, 6, 1])[s]";
    const std::string lvl =
        "SELECT *, round(60 + " + eff + " + 10 * " + nrm(1) + ", 1) AS prior_score, round(greatest(0, 6 + 3 * " + nrm(2) + "), 1) AS study_hours_week, "
        "round(least(100, 80 + 10 * " + nrm(3) + "), 1) AS attendance_pct, CASE WHEN " + u(5) + " < CASE WHEN s IN (2, 4) THEN 0.7 ELSE 0.2 END THEN 'yes' ELSE 'no' END AS tutoring, " +
        eff + " AS e FROM (" + base + ")";
    const std::string scored =
        "SELECT *, round(prior_score * 0.5 + 30 + 1.8 * study_hours_week + 0.15 * (attendance_pct - 80) + CASE WHEN tutoring = 'yes' THEN 4 ELSE 0 END + 0.8 * e + 5 * " + nrm(4) +
        ", 1) AS final_score FROM (" + lvl + ")";
    return "SELECT student_id, 'School ' || CAST(s AS VARCHAR) AS school, prior_score, study_hours_week, attendance_pct, tutoring, final_score, "
           "CASE WHEN final_score >= 60 THEN 'yes' ELSE 'no' END AS passed FROM (" + scored + ") ORDER BY student_id";
}

std::string clinicSql() {
    const std::string base =
        "SELECT i, 900001 + i AS visit_id, 'P' || lpad(CAST(1 + CAST(floor(" + u(1) + " * 1500) AS INTEGER) AS VARCHAR), 5, '0') AS patient_id, "
        "DATE '2023-01-01' + CASE WHEN " + u(3) + " < 0.3 THEN 334 + CAST(floor(" + u(5) + " * 90) AS INTEGER) ELSE CAST(floor(" + u(2) + " * 730) AS INTEGER) END AS visit_date, " +
        pick("'Clinic A', 'Clinic B', 'Clinic C', 'Clinic D', 'Clinic E'", 5, 4) + " AS clinic, " + pick("'18-29', '30-44', '45-59', '60-69', '70+'", 5, 6) + " AS age_band, "
        "CASE WHEN " + u(7) + " < 0.5 THEN 'new' ELSE 'standard' END AS treatment FROM range(4000) r(i)";
    return "SELECT visit_id, patient_id, visit_date, clinic, age_band, treatment, "
           "CAST(round(exp(3 + 0.6 * " + nrm(8) + " + CASE WHEN clinic = 'Clinic D' THEN 0.5 ELSE 0 END)) AS INTEGER) AS wait_minutes, "
           "CAST(greatest(1, round(14 - CASE WHEN treatment = 'new' THEN 3 ELSE 0 END + CASE WHEN age_band = '70+' THEN 4 ELSE 0 END + 3 * " + nrm(9) + ")) AS INTEGER) AS recovery_days, "
           "CASE WHEN " + u(10) + " < CASE WHEN age_band = '70+' THEN 0.25 ELSE 0.08 END + CASE WHEN treatment = 'standard' THEN 0.03 ELSE 0 END THEN 'yes' ELSE 'no' END AS readmitted "
           "FROM (" + base + ") ORDER BY visit_date, visit_id";
}

std::string itLogsSql() {
    const std::string base =
        "SELECT i, TIMESTAMP '2024-05-06 00:00:00' + INTERVAL 1 SECOND * CAST(floor(i * 75.6 + " + u(1) + " * 60) AS BIGINT) AS ts, " +
        pick("'api', 'auth', 'payments', 'search', 'web'", 5, 2) + " AS service, 'host-' || lpad(CAST(1 + CAST(floor(" + u(3) + " * 10) AS INTEGER) AS VARCHAR), 2, '0') AS host FROM range(8000) r(i)";
    const std::string slow = "service = 'search' AND ts >= TIMESTAMP '2024-05-10 14:00:00' AND ts < TIMESTAMP '2024-05-10 16:00:00'";
    const std::string req =
        "SELECT *, '/' || service || '/' || " + pick("'list', 'get', 'update'", 3, 4) + " AS endpoint, round(exp(4 + 0.5 * " + nrm(5) + ") * CASE WHEN " + slow + " THEN 6 ELSE 1 END, 1) AS latency_ms, "
        "CASE WHEN " + u(6) + " < CASE WHEN service = 'payments' THEN 0.12 WHEN host = 'host-07' THEN 0.10 ELSE 0.02 END THEN 1 ELSE 0 END AS failed_request FROM (" + base + ")";
    return "SELECT ts, service, host, endpoint, CASE WHEN failed_request = 1 THEN 'ERROR' WHEN latency_ms > 300 THEN 'WARN' ELSE 'INFO' END AS level, "
           "CASE WHEN failed_request = 1 THEN " + pick("500, 503", 2, 7) + " WHEN " + u(8) + " < 0.03 THEN 404 ELSE 200 END AS status_code, latency_ms, failed_request, "
           "CASE WHEN failed_request = 1 THEN 'Request to ' || endpoint || ' failed: ' || " + pick("'upstream timeout after 30000 ms', 'connection reset by peer', 'database pool exhausted'", 3, 9) +
           " ELSE 'Handled ' || endpoint || ' in ' || CAST(latency_ms AS VARCHAR) || ' ms for client ' || CAST(1000 + CAST(floor(" + u(10) + " * 9000) AS INTEGER) AS VARCHAR) END AS message "
           "FROM (" + req + ") ORDER BY ts";
}

}  // namespace

std::vector<std::pair<std::string, std::string>> documentFiles() {
    return {
        {"returns_policy.md",
         "# Returns policy\n\n"
         "Customers may return any item within 30 days of delivery. The item must be unused and in its original box.\n\n"
         "Refunds are paid to the original payment method within 5 working days after the parcel reaches the warehouse.\n\n"
         "# Exceptions\n\n"
         "Gift cards, opened software and made-to-order furniture cannot be returned. Damaged items are replaced first; a refund is offered only when no replacement is in stock.\n\n"
         "# Return shipping\n\n"
         "Return shipping is free for orders over EUR 50.00. For smaller orders a fee of EUR 4.95 is taken from the refund.\n"},
        {"delivery_notes.md",
         "# Delivery times\n\n"
         "Standard delivery takes 2 to 4 working days. Express delivery (EUR 9.90) arrives the next working day when ordered before 14:00.\n\n"
         "# Late deliveries\n\n"
         "Order SO-10482 placed on 2026-03-02 arrived on 2026-03-11, seven days late, because the carrier lost the first parcel. The customer received a voucher of EUR 10.00.\n\n"
         "Order SO-10517 placed on 2026-03-05 arrived on 2026-03-09. The delay of two days was caused by a missing house number.\n\n"
         "# Carriers\n\n"
         "Parcels up to 30 kg go with the national post; larger items such as sofas and wardrobes go with a freight partner who calls the customer to book a slot.\n"},
        {"support_faq.txt",
         "# Accounts\n\n"
         "To change the email address of an account, open Settings, choose Account and enter the new address. A confirmation link is sent to both addresses.\n\n"
         "Passwords must have at least 12 characters. After five wrong attempts the account is locked for 15 minutes.\n\n"
         "# Payments\n\n"
         "We accept cards, bank transfer and invoice. Invoices are due within 14 days; a reminder is sent after 21 days with a fee of EUR 2.50.\n\n"
         "# Contact\n\n"
         "The support team answers on working days from 08:00 to 18:00. Most questions are answered within one working day.\n"},
    };
}

std::string appLogText(std::uint32_t entries, std::uint64_t seed) {
    std::uint64_t x = seed * 6364136223846793005ULL + 1442695040888963407ULL;
    const auto next = [&](std::uint32_t n) {  // an LCG is enough for a sample
        x = x * 6364136223846793005ULL + 1442695040888963407ULL;
        return std::uint32_t((x >> 33) % n);
    };
    static const char* paths[] = {"/api/orders", "/api/products", "/api/cart", "/api/users/me", "/checkout"};
    std::string out;
    char line[256];
    std::uint64_t ms = 0;  // since 2024-05-06 00:00:00
    for (std::uint32_t i = 0; i < entries; ++i) {
        ms += 20000 + next(50000);
        const std::uint64_t s = ms / 1000;
        char when[40];
        std::snprintf(when, sizeof when, "2024-05-06 %02u:%02u:%02u,%03u", unsigned(s / 3600 % 24), unsigned(s / 60 % 60), unsigned(s % 60), unsigned(ms % 1000));
        const std::uint32_t k = i == entries / 3 ? 100 : i == 2 * entries / 3 ? 101 : next(100);
        if (k < 40)
            std::snprintf(line, sizeof line, "%s INFO  [http-%u] GET %s/%u took %u ms", when, next(8), paths[next(5)], 1000 + next(9000), 5 + next(300));
        else if (k < 55)
            std::snprintf(line, sizeof line, "%s INFO  [auth] User u%u logged in from 10.0.%u.%u", when, 100 + next(400), next(4), 1 + next(250));
        else if (k < 70)
            std::snprintf(line, sizeof line, "%s DEBUG [cache] Cache miss for key product:%u", when, next(5000));
        else if (k < 80)
            std::snprintf(line, sizeof line, "%s INFO  [orders] Order %u placed with %u items", when, 50000 + i, 1 + next(6));
        else if (k < 88)
            std::snprintf(line, sizeof line, "%s WARN  [payments] Payment provider timeout after %u ms, retry %u of 3", when, 3000 + next(4000), 1 + next(3));
        else if (k < 94)
            std::snprintf(line, sizeof line, "%s WARN  [disk] Disk usage at %u%% on /var/data", when, 80 + next(15));
        else if (k < 98)
            std::snprintf(line, sizeof line, "%s INFO  [scheduler] Job cleanup finished in %u s", when, 1 + next(40));
        else if (k < 100)
            std::snprintf(line, sizeof line,
                          "%s ERROR [mail] Failed to send email to user u%u: connection refused\n"
                          "java.net.ConnectException: Connection refused\n"
                          "    at shop.mail.Sender.send(Sender.java:88)\n"
                          "    at shop.jobs.Notify.run(Notify.java:41)",
                          when, 100 + next(400));
        else if (k == 100)
            std::snprintf(line, sizeof line, "%s INFO  [admin] Configuration reloaded by admin", when);
        else
            std::snprintf(line, sizeof line, "%s ERROR [worker-3] Out of memory while building the nightly report", when);
        out += line;
        out += '\n';
    }
    return out;
}

const std::vector<Sample>& allSamples() {
    static const std::vector<Sample> all = {Sample::Customers, Sample::Sensors, Sample::Tickets};
    return all;
}

const std::vector<Sample>& analystSamples() {
    static const std::vector<Sample> all = {Sample::RetailSales,    Sample::Subscriptions, Sample::MachineFailures, Sample::LabExperiment,
                                            Sample::StudentResults, Sample::ClinicVisits,  Sample::ItLogs};
    return all;
}

const char* fileStem(Sample s) {
    switch (s) {
        case Sample::Customers: return "sample_customers";
        case Sample::Sensors: return "sample_sensors";
        case Sample::Tickets: return "sample_tickets";
        case Sample::RetailSales: return "sample_retail_sales";
        case Sample::Subscriptions: return "sample_subscriptions";
        case Sample::MachineFailures: return "sample_machine_failures";
        case Sample::LabExperiment: return "sample_lab_experiment";
        case Sample::StudentResults: return "sample_student_results";
        case Sample::ClinicVisits: return "sample_clinic_visits";
        case Sample::ItLogs: return "sample_it_logs";
    }
    return "";
}

const char* sampleTitle(Sample s) {
    switch (s) {
        case Sample::Customers: return "Customers";
        case Sample::Sensors: return "Machine sensors";
        case Sample::Tickets: return "Support tickets";
        case Sample::RetailSales: return "Retail sales";
        case Sample::Subscriptions: return "Subscription churn";
        case Sample::MachineFailures: return "Machine failures";
        case Sample::LabExperiment: return "Lab experiment";
        case Sample::StudentResults: return "Student results";
        case Sample::ClinicVisits: return "Clinic visits";
        case Sample::ItLogs: return "IT logs";
    }
    return "";
}

std::uint64_t rowCount(Sample s) {
    switch (s) {
        case Sample::Customers: return 2006;
        case Sample::Sensors: return 36261;  // 36,288 - 31 (gap) + 4 (repeated rows)
        case Sample::Tickets: return 423;
        case Sample::RetailSales: return 6000;
        case Sample::Subscriptions: return 3000;
        case Sample::MachineFailures: return 3923;  // 40 machines x 120 days, cut after each failure
        case Sample::LabExperiment: return 480;
        case Sample::StudentResults: return 1500;
        case Sample::ClinicVisits: return 4000;
        case Sample::ItLogs: return 8000;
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
        case Sample::RetailSales: return retailSql();
        case Sample::Subscriptions: return subscriptionsSql();
        case Sample::MachineFailures: return machineFailuresSql();
        case Sample::LabExperiment: return labSql();
        case Sample::StudentResults: return studentsSql();
        case Sample::ClinicVisits: return clinicSql();
        case Sample::ItLogs: return itLogsSql();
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
