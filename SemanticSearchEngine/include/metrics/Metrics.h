#pragma once

#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

// Per-route request counters and latency percentiles, measured in the server.
// Percentiles are computed over a sliding window of the most recent requests per
// route (window size given at construction); counts and sums cover all requests
// since start.
class Metrics
{
public:
    explicit Metrics(std::size_t window = 10000);

    void record(const std::string& route, int status, double millis);

    struct RouteSummary
    {
        std::string route;
        std::uint64_t count = 0;
        std::uint64_t errors = 0; // status >= 500
        double sumMs = 0;
        double p50 = 0, p95 = 0, p99 = 0, max = 0; // over the window
        std::size_t windowSize = 0;
        std::map<int, std::uint64_t> byStatus;
    };
    std::vector<RouteSummary> summary() const;

    // Prometheus text exposition format (summary metric with quantiles).
    std::string prometheus(const std::vector<std::pair<std::string, double>>& gauges) const;

    // Nearest-rank percentile of an already sorted sample (q in [0,1]).
    static double percentile(const std::vector<double>& sorted, double q);

    // "/documents/42" -> "/documents/{id}" so ids do not explode the label set.
    static std::string routeLabel(const std::string& method, const std::string& path);

private:
    struct Route
    {
        std::uint64_t count = 0;
        std::uint64_t errors = 0;
        double sumMs = 0;
        std::vector<double> ring;
        std::size_t next = 0;
        std::map<int, std::uint64_t> byStatus;
    };
    std::size_t window_;
    mutable std::mutex mutex_;
    std::map<std::string, Route> routes_;
};
