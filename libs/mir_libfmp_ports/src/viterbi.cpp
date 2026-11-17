// SPDX-License-Identifier: MIT
#include <mir_libfmp_ports/chords.h>
#include "matrix.h"
#include <dsp_kernels/sparse_markov.h>
#include <limits>
namespace mir_libfmp_ports {
namespace {
void geometry(const Matrix &a, const std::vector<double> &initial, const Matrix &b) {
    const auto n = detail::columns(b);
    if (a.empty() || a.size() != detail::columns(a) || initial.size() != a.size() || b.size() != a.size())
        throw std::invalid_argument("HMM source state dimensions differ");
    if (!n || a.size() > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max()) + 1)
        throw std::invalid_argument("Source viterbi requires an observation and representable state indices");
}
Matrix log_matrix(Matrix x) {
    for (auto &row : x)
        for (auto &v : row)
            v = std::log(v + std::numeric_limits<double>::min());
    return x;
}
std::vector<double> log_initial(std::vector<double> x) {
    for (auto &v : x)
        v = std::log(v + std::numeric_limits<double>::min());
    return x;
}
using Predecessor = dsp_kernels::ViterbiPredecessor<double, std::size_t>;

Predecessor maximum_predecessor(const Matrix &a, const Matrix &d, std::size_t n, std::size_t i, bool logarithmic) {
    const auto candidate = [&](std::size_t k) {
        const double transition = a[k][i], previous = d[k][n - 1];
        return Predecessor{logarithmic ? transition + previous : transition * previous, k};
    };
    const auto better = [](double next, double best) { return !std::isnan(best) && (std::isnan(next) || next > best); };
    return dsp_kernels::viterbi_transition_max(1, a.size(), candidate(0), candidate, better);
}
void advance(ViterbiResult &out, const Matrix &a, const Matrix &b, std::size_t n, bool logarithmic) {
    for (std::size_t i = 0; i < a.size(); ++i) {
        const auto best = maximum_predecessor(a, out.accumulated, n, i, logarithmic);
        out.accumulated[i][n] = logarithmic ? best.score + b[i][n] : best.score * b[i][n];
        out.predecessors[i][n - 1] = static_cast<std::int32_t>(best.index);
    }
}
void backtrack(ViterbiResult &out) {
    const auto n = out.states.size();
    out.states[n - 1] = static_cast<std::int32_t>(detail::argmax(detail::column(out.accumulated, n - 1)));
    for (std::size_t i = n - 1; i > 0; --i)
        out.states[i - 1] = out.predecessors[static_cast<std::size_t>(out.states[i])][i - 1];
    for (std::size_t i = 0; i < n; ++i)
        out.state_matrix[static_cast<std::size_t>(out.states[i])][i] = 1;
}
double initial_cost(double initial, double observation, bool logarithmic, bool float32_product) {
    if (logarithmic)
        return initial + observation;
    if (float32_product)
        return static_cast<double>(static_cast<float>(initial) * static_cast<float>(observation));
    return initial * observation;
}
ViterbiResult decode(const Matrix &a, const std::vector<double> &c, const Matrix &b, bool logarithmic,
                     bool float32_product = false) {
    geometry(a, c, b);
    const auto n = detail::columns(b);
    ViterbiResult out{std::vector<std::int32_t>(n), detail::zeros(a.size(), n), detail::izeros(a.size(), n - 1),
                      detail::izeros(a.size(), n)};
    for (std::size_t i = 0; i < a.size(); ++i)
        out.accumulated[i][0] = initial_cost(c[i], b[i][0], logarithmic, float32_product);
    for (std::size_t time = 1; time < n; ++time)
        advance(out, a, b, time, logarithmic);
    backtrack(out);
    return out;
}
Matrix observed(const Matrix &b, const std::vector<std::int64_t> &observations) {
    const auto cols = detail::columns(b);
    auto out = detail::zeros(b.size(), observations.size());
    for (std::size_t n = 0; n < observations.size(); ++n) {
        auto o = observations[n];
        if (o < 0)
            o += static_cast<std::int64_t>(cols);
        if (o < 0 || static_cast<std::uint64_t>(o) >= cols)
            throw std::invalid_argument("Observation index outside source emission matrix");
        for (std::size_t i = 0; i < b.size(); ++i)
            out[i][n] = b[i][static_cast<std::size_t>(o)];
    }
    return out;
}
} // namespace
ViterbiResult viterbi(const Matrix &a, const std::vector<double> &c, const Matrix &b,
                      const std::vector<std::int64_t> &o) {
    return decode(a, c, observed(b, o), false);
}
ViterbiResult viterbi_log(const Matrix &a, const std::vector<double> &c, const Matrix &b,
                          const std::vector<std::int64_t> &o) {
    return decode(log_matrix(a), log_initial(c), log_matrix(observed(b, o)), true);
}
ViterbiResult viterbi_log_likelihood(const Matrix &a, const std::vector<double> &c, const Matrix &b) {
    return decode(log_matrix(a), log_initial(c), log_matrix(b), true);
}

ViterbiResult viterbi(const Matrix &a, const std::vector<float> &c, const Matrix32 &b,
                      const std::vector<std::int64_t> &o) {
    return decode(a, detail::promote(c), observed(detail::promote(b), o), false, true);
}
ViterbiResult viterbi(const Matrix32 &a, const std::vector<float> &c, const Matrix32 &b,
                      const std::vector<std::int64_t> &o) {
    return viterbi(detail::promote(a), c, b, o);
}
ViterbiResult viterbi_log(const Matrix32 &a, const std::vector<float> &c, const Matrix32 &b,
                          const std::vector<std::int64_t> &o) {
    return viterbi_log(detail::promote(a), detail::promote(c), detail::promote(b), o);
}
ViterbiResult viterbi_log_likelihood(const Matrix32 &a, const std::vector<float> &c, const Matrix32 &b) {
    return viterbi_log_likelihood(detail::promote(a), detail::promote(c), detail::promote(b));
}

} // namespace mir_libfmp_ports
