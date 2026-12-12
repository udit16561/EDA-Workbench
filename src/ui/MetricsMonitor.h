#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

#include <vector>

#include "core/ProcessMetrics.h"

namespace eda::ui {

// Measures GUI event-loop responsiveness: a 20 ms timer records how late each
// tick fires. Lateness ~0 means the GUI thread is free; a blocked GUI thread
// shows up directly as large lateness. Keeps a rolling window of samples.
class UiLagProbe : public QObject {
    Q_OBJECT
public:
    explicit UiLagProbe(int intervalMs = 20, int windowSamples = 500, QObject* parent = nullptr);
    void start();
    void stop();
    void reset();

    double maxLagMs() const;
    double percentileLagMs(double p) const;  // p in [0,1]
    int sampleCount() const { return int(samples_.size()); }

private:
    void tick();
    int intervalMs_;
    std::size_t window_;
    QTimer timer_;
    QElapsedTimer clock_;
    qint64 lastNs_ = 0;
    std::vector<double> samples_;  // ring buffer
    std::size_t next_ = 0;
};

struct MetricsSample {
    MemorySnapshot memory;
    double uiLagP95Ms = 0.0;
    double uiLagMaxMs = 0.0;
};

class MetricsMonitor : public QObject {
    Q_OBJECT
public:
    explicit MetricsMonitor(QObject* parent = nullptr);
    const UiLagProbe& lagProbe() const { return probe_; }

signals:
    void sampled(const eda::ui::MetricsSample& sample);

private:
    UiLagProbe probe_;
    QTimer timer_;
};

}  // namespace eda::ui

Q_DECLARE_METATYPE(eda::ui::MetricsSample)
