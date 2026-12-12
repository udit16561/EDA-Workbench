#include "analytics/NumericSummary.h"

#include <Eigen/Core>

#include <cmath>
#include <limits>
#include <vector>

namespace eda::analytics {

namespace {

struct Partial {
    std::int64_t n = 0;
    double mean = 0.0;
    double m2 = 0.0;  // sum of squared deviations
    double min = std::numeric_limits<double>::infinity();
    double max = -std::numeric_limits<double>::infinity();
};

// Two-pass moments on a dense block (stable: deviations from the block mean).
Partial momentsOf(const Eigen::Ref<const Eigen::VectorXd>& x) {
    Partial p;
    p.n = x.size();
    if (p.n == 0) return p;
    p.mean = x.mean();
    p.m2 = (x.array() - p.mean).square().sum();
    p.min = x.minCoeff();
    p.max = x.maxCoeff();
    return p;
}

// Chan, Golub & LeVeque pairwise combination of partial moments.
Partial combine(const Partial& a, const Partial& b) {
    if (a.n == 0) return b;
    if (b.n == 0) return a;
    Partial r;
    r.n = a.n + b.n;
    const double delta = b.mean - a.mean;
    r.mean = a.mean + delta * static_cast<double>(b.n) / static_cast<double>(r.n);
    r.m2 = a.m2 + b.m2 + delta * delta * static_cast<double>(a.n) * static_cast<double>(b.n) / static_cast<double>(r.n);
    r.min = std::min(a.min, b.min);
    r.max = std::max(a.max, b.max);
    return r;
}

template <typename ArrayT>
void collect(const ArrayT& arr, std::vector<double>& out, NumericSummary& s) {
    out.clear();
    out.reserve(static_cast<std::size_t>(arr.length()));
    for (std::int64_t i = 0; i < arr.length(); ++i) {
        if (arr.IsNull(i)) {
            ++s.nulls;
            continue;
        }
        const double v = static_cast<double>(arr.Value(i));
        if (std::isnan(v)) {
            ++s.nans;
        } else if (std::isinf(v)) {
            ++s.infs;
        } else {
            out.push_back(v);
        }
    }
}

}  // namespace

Result<NumericSummary> summarize(const arrow::ChunkedArray& column) {
    NumericSummary s;
    Partial total;
    std::vector<double> scratch;
    using T = arrow::Type;

    for (const auto& chunk : column.chunks()) {
        if (chunk->length() == 0) continue;
        if (chunk->type_id() == T::DOUBLE && chunk->null_count() == 0) {
            const auto& d = static_cast<const arrow::DoubleArray&>(*chunk);
            Eigen::Map<const Eigen::VectorXd> x(d.raw_values(), d.length());  // zero-copy view of the Arrow buffer
            if (x.allFinite()) {
                total = combine(total, momentsOf(x));
                ++s.zeroCopyChunks;
                continue;
            }
        }
        switch (chunk->type_id()) {
            case T::DOUBLE: collect(static_cast<const arrow::DoubleArray&>(*chunk), scratch, s); break;
            case T::FLOAT: collect(static_cast<const arrow::FloatArray&>(*chunk), scratch, s); break;
            case T::INT8: collect(static_cast<const arrow::Int8Array&>(*chunk), scratch, s); break;
            case T::INT16: collect(static_cast<const arrow::Int16Array&>(*chunk), scratch, s); break;
            case T::INT32: collect(static_cast<const arrow::Int32Array&>(*chunk), scratch, s); break;
            case T::INT64: collect(static_cast<const arrow::Int64Array&>(*chunk), scratch, s); break;
            case T::UINT8: collect(static_cast<const arrow::UInt8Array&>(*chunk), scratch, s); break;
            case T::UINT16: collect(static_cast<const arrow::UInt16Array&>(*chunk), scratch, s); break;
            case T::UINT32: collect(static_cast<const arrow::UInt32Array&>(*chunk), scratch, s); break;
            case T::UINT64: collect(static_cast<const arrow::UInt64Array&>(*chunk), scratch, s); break;
            default:
                return Status(ErrorCode::InvalidArgument,
                              "Numeric summary does not support Arrow type " + chunk->type()->ToString());
        }
        ++s.copiedChunks;
        Eigen::Map<const Eigen::VectorXd> x(scratch.data(), static_cast<Eigen::Index>(scratch.size()));
        total = combine(total, momentsOf(x));
    }

    s.count = total.n;
    if (total.n > 0) {
        s.mean = total.mean;
        s.min = total.min;
        s.max = total.max;
        s.varianceSample = total.n > 1 ? total.m2 / static_cast<double>(total.n - 1) : 0.0;
    }
    return s;
}

}  // namespace eda::analytics
