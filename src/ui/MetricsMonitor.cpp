#include "ui/MetricsMonitor.h"

#include <algorithm>

namespace eda::ui {

UiLagProbe::UiLagProbe(int intervalMs, int windowSamples, QObject* parent)
    : QObject(parent), intervalMs_(intervalMs), window_(std::size_t(std::max(1, windowSamples))) {
    timer_.setTimerType(Qt::PreciseTimer);
    timer_.setInterval(intervalMs_);
    connect(&timer_, &QTimer::timeout, this, &UiLagProbe::tick);
}

void UiLagProbe::start() {
    clock_.start();
    lastNs_ = clock_.nsecsElapsed();
    timer_.start();
}

void UiLagProbe::stop() { timer_.stop(); }

void UiLagProbe::reset() {
    samples_.clear();
    next_ = 0;
    lastNs_ = clock_.isValid() ? clock_.nsecsElapsed() : 0;
}

void UiLagProbe::tick() {
    const qint64 now = clock_.nsecsElapsed();
    const double lateness = std::max(0.0, double(now - lastNs_) / 1e6 - intervalMs_);
    lastNs_ = now;
    if (samples_.size() < window_) {
        samples_.push_back(lateness);
    } else {
        samples_[next_] = lateness;
        next_ = (next_ + 1) % window_;
    }
}

double UiLagProbe::maxLagMs() const {
    return samples_.empty() ? 0.0 : *std::max_element(samples_.begin(), samples_.end());
}

double UiLagProbe::percentileLagMs(double p) const {
    if (samples_.empty()) return 0.0;
    std::vector<double> s(samples_);
    const auto k = std::size_t(std::clamp(p, 0.0, 1.0) * double(s.size() - 1));
    std::nth_element(s.begin(), s.begin() + std::ptrdiff_t(k), s.end());
    return s[k];
}

MetricsMonitor::MetricsMonitor(QObject* parent) : QObject(parent), probe_(20, 500, this) {
    qRegisterMetaType<eda::ui::MetricsSample>();
    probe_.start();
    timer_.setInterval(1000);
    connect(&timer_, &QTimer::timeout, this, [this] {
        MetricsSample s;
        s.memory = currentMemory();  // one cheap syscall; safe on the GUI thread
        s.uiLagP95Ms = probe_.percentileLagMs(0.95);
        s.uiLagMaxMs = probe_.maxLagMs();
        emit sampled(s);
    });
    timer_.start();
}

}  // namespace eda::ui
