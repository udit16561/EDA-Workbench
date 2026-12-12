#pragma once
// Event markers on a time series (v1.1c). Any table with a time column can be the event table.
//  * buildEventMatches joins every event once to the series (as-of join): the last series row at or
//    before the event, of the same group when one is given, and not older than the tolerance;
//  * eventMarkers reads the events of the visible window: one marker each or, when there are too
//    many, counts per bucket. Qt-free; run inside jobs.

#include <string>
#include <vector>

#include "data/charts/ChartData.h"

namespace eda::data::charts {

struct EventSpec {
    std::string relation;     // event table (quoted)
    std::string time;         // start of the event
    std::string end;          // optional: end time; an end that is missing or not after the start = a moment
    std::string label;        // optional: text shown for the event
    std::string entity;       // optional: the group column, matched to the group column of the series
    double tolerance = 3600;  // seconds; 0 = no limit
};

struct EventMatches {
    std::string table;
    std::vector<std::string> columns;  // series columns with a value per event, in order
};
// `filter`: the group shown in the chart. Events of other groups are left out when the event table
// has a group column. Several series rows with the matched time: the mean of their values.
Result<EventMatches> buildEventMatches(Connection& conn, const EventSpec& spec, const std::string& relation,
                                       const std::string& timeColumn, const std::string& entityColumn,
                                       const std::vector<std::string>& columns, const Filter& filter = {},
                                       const ExecuteOptions& exec = {});

struct EventMarker {
    double t = 0;                // start (a bucket: its first event), epoch seconds
    double end = 0;              // NaN = a moment; always NaN for a bucket of several events
    std::uint64_t count = 1;     // events in this marker
    std::uint64_t matched = 0;   // of them, with a series row
    std::string label, entity;   // one event only
    double rowTime = 0;          // time of the matched series row (one event only; NaN = none)
    std::vector<double> values;  // its values, as EventMatches::columns (NaN = none)
};
struct EventMarkers {
    std::vector<EventMarker> markers;       // by time
    std::uint64_t events = 0, matched = 0;  // in the window
    bool grouped = false;
};
// Events that overlap [t0, t1].
Result<EventMarkers> eventMarkers(Connection& conn, const EventMatches& matches, double t0, double t1, int maxMarkers,
                                  const ExecuteOptions& exec = {});

}  // namespace eda::data::charts
