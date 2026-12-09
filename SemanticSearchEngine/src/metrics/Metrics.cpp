#include "metrics/Metrics.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <sstream>

Metrics::Metrics(std::size_t window) : window_(std::max<std::size_t>(window, 1)) {}

void Metrics::record(const std::string& route, int status, double millis)
{
    std::lock_guard<std::mutex> lock(mutex_);
    Route& r = routes_[route];
    ++r.count;
    if (status >= 500) ++r.errors;
    r.sumMs += millis;
    ++r.byStatus[status];
    if (r.ring.size() < window_)
        r.ring.push_back(millis);
    else
        r.ring[r.next] = millis;
    r.next = (r.next + 1) % window_;
}

double Metrics::percentile(const std::vector<double>& sorted, double q)
{
    if (sorted.empty()) return 0;
    // nearest rank: smallest value with at least q of the sample at or below it
    const auto rank = static_cast<size_t>(std::ceil(q * static_cast<double>(sorted.size())));
    return sorted[std::min(sorted.size(), std::max<size_t>(rank, 1)) - 1];
}

std::vector<Metrics::RouteSummary> Metrics::summary() const
{
    std::vector<RouteSummary> out;
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& [name, r] : routes_)
    {
        RouteSummary s;
        s.route = name;
        s.count = r.count;
        s.errors = r.errors;
        s.sumMs = r.sumMs;
        s.byStatus = r.byStatus;
        std::vector<double> sorted = r.ring;
        std::sort(sorted.begin(), sorted.end());
        s.windowSize = sorted.size();
        s.p50 = percentile(sorted, 0.50);
        s.p95 = percentile(sorted, 0.95);
        s.p99 = percentile(sorted, 0.99);
        s.max = sorted.empty() ? 0 : sorted.back();
        out.push_back(std::move(s));
    }
    return out;
}

std::string Metrics::routeLabel(const std::string& method, const std::string& path)
{
    std::string out;
    std::istringstream in(path);
    std::string seg;
    bool first = true;
    while (std::getline(in, seg, '/'))
    {
        if (first)
        {
            first = false;
            continue; // leading empty segment
        }
        const bool numeric = !seg.empty() && std::all_of(seg.begin(), seg.end(), [](unsigned char c) {
            return std::isdigit(c);
        });
        out += "/" + (numeric ? std::string("{id}") : seg);
    }
    if (out.empty()) out = "/";
    return method + " " + out;
}

std::string Metrics::prometheus(const std::vector<std::pair<std::string, double>>& gauges) const
{
    std::ostringstream os;
    const auto rs = summary();
    os << "# HELP sse_http_request_duration_ms Request latency measured in the server (quantiles over the last "
       << window_ << " requests per route).\n# TYPE sse_http_request_duration_ms summary\n";
    for (const auto& r : rs)
    {
        const std::string l = "route=\"" + r.route + "\"";
        os << "sse_http_request_duration_ms{" << l << ",quantile=\"0.5\"} " << r.p50 << "\n";
        os << "sse_http_request_duration_ms{" << l << ",quantile=\"0.95\"} " << r.p95 << "\n";
        os << "sse_http_request_duration_ms{" << l << ",quantile=\"0.99\"} " << r.p99 << "\n";
        os << "sse_http_request_duration_ms_sum{" << l << "} " << r.sumMs << "\n";
        os << "sse_http_request_duration_ms_count{" << l << "} " << r.count << "\n";
    }
    os << "# HELP sse_http_requests_total Requests by route and status.\n# TYPE sse_http_requests_total counter\n";
    for (const auto& r : rs)
        for (const auto& [status, n] : r.byStatus)
            os << "sse_http_requests_total{route=\"" << r.route << "\",status=\"" << status << "\"} " << n << "\n";
    for (const auto& [name, value] : gauges) os << "# TYPE " << name << " gauge\n" << name << " " << value << "\n";
    return os.str();
}
