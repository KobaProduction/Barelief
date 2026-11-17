// SPDX-License-Identifier: BSD-3-Clause
// SciPy1.18.1 DPSS singleton source path; LAPACK3.12.0 DSTEBZ/DLAEBZ,
// DSTEIN/DLAGTF/DLAGTS/DLARNV/DLARUV decomposition. Only the requested
// principal eigenpair of this irreducible tridiagonal is needed. No LAPACK link.
// Source driver/rounding equivalence is a separate independent review gate.
#include "window_internal.h"
#include <numbers>
#include <numeric>
namespace mir_librosa_ports::detail {
namespace {
struct ProlateMatrix {
    std::vector<double> diagonal, offdiagonal;
};
ProlateMatrix prolate_matrix(std::size_t length, double nw) {
    ProlateMatrix out{std::vector<double>(length), std::vector<double>(length - 1)};
    const auto size = static_cast<double>(length), cosine = std::cos(2 * std::numbers::pi * nw / size);
    for (std::size_t k = 0; k < length; ++k) {
        const auto x = (size - 1 - 2 * static_cast<double>(k)) / 2;
        out.diagonal[k] = x * x * cosine;
    }
    for (std::size_t k = 1; k < length; ++k)
        out.offdiagonal[k - 1] = static_cast<double>(k) * (size - static_cast<double>(k)) / 2;
    return out;
}
struct EigenInterval {
    double low, high, pivmin, abstol;
};
EigenInterval eigen_interval(const ProlateMatrix &t) {
    double low = t.diagonal[0], high = low, pivmin = 1;
    for (std::size_t k = 0; k < t.diagonal.size(); ++k) {
        const auto left = k ? std::abs(t.offdiagonal[k - 1]) : 0,
                   right = k < t.offdiagonal.size() ? std::abs(t.offdiagonal[k]) : 0;
        low = std::min(low, t.diagonal[k] - left - right);
        high = std::max(high, t.diagonal[k] + left + right);
        if (k < t.offdiagonal.size())
            pivmin = std::max(pivmin, t.offdiagonal[k] * t.offdiagonal[k]);
    }
    const auto norm = std::max(std::abs(low), std::abs(high)), ulp = std::numeric_limits<double>::epsilon();
    pivmin *= std::numeric_limits<double>::min();
    const auto widening = 2.1 * norm * ulp * static_cast<double>(t.diagonal.size());
    return {low - widening - 4.2 * pivmin, high + widening + 2.1 * pivmin, pivmin, ulp * norm};
}
std::size_t sturm_count(const ProlateMatrix &t, double shift, double pivmin) {
    double pivot = t.diagonal[0] - shift;
    std::size_t count = 0;
    if (pivot <= pivmin) {
        ++count;
        pivot = std::min(pivot, -pivmin);
    }
    for (std::size_t k = 1; k < t.diagonal.size(); ++k) {
        pivot = t.diagonal[k] - t.offdiagonal[k - 1] * t.offdiagonal[k - 1] / pivot - shift;
        if (pivot <= pivmin) {
            ++count;
            pivot = std::min(pivot, -pivmin);
        }
    }
    return count;
}
double principal_eigenvalue(const ProlateMatrix &t) {
    auto interval = eigen_interval(t);
    const auto relative = 2 * std::numeric_limits<double>::epsilon();
    for (std::size_t iteration = 0; iteration < 1075; ++iteration) {
        const auto middle = (interval.low + interval.high) / 2;
        const auto tolerance = std::max(
            {interval.abstol, interval.pivmin, relative * std::max(std::abs(interval.low), std::abs(interval.high))});
        if (interval.high - interval.low < tolerance || middle == interval.low || middle == interval.high)
            return middle;
        if (sturm_count(t, middle, interval.pivmin) < t.diagonal.size())
            interval.low = middle;
        else
            interval.high = middle;
    }
    throw WindowError("LinAlgError", "Source principal-eigenvalue bisection did not converge");
}
struct ProlateFactors {
    std::vector<double> diagonal, upper, lower, second;
    std::vector<bool> interchange;
};
void factor_interchange(ProlateFactors &f, std::size_t k) {
    const auto multiplier = f.diagonal[k] / f.lower[k];
    f.diagonal[k] = f.lower[k];
    const auto next = f.diagonal[k + 1];
    f.diagonal[k + 1] = f.upper[k] - multiplier * next;
    if (k + 1 < f.upper.size()) {
        f.second[k] = f.upper[k + 1];
        f.upper[k + 1] = -multiplier * f.second[k];
    }
    f.upper[k] = next;
    f.lower[k] = multiplier;
    f.interchange[k] = true;
}
void factor_step(ProlateFactors &f, std::size_t k, double &scale1) {
    double scale2 = std::abs(f.lower[k]) + std::abs(f.diagonal[k + 1]);
    if (k + 1 < f.upper.size())
        scale2 += std::abs(f.upper[k + 1]);
    const auto pivot1 = f.diagonal[k] == 0 ? 0 : std::abs(f.diagonal[k]) / scale1;
    if (f.lower[k] == 0) {
        scale1 = scale2;
        return;
    }
    const auto pivot2 = std::abs(f.lower[k]) / scale2;
    if (pivot2 > pivot1) {
        factor_interchange(f, k);
        return;
    }
    scale1 = scale2;
    f.lower[k] /= f.diagonal[k];
    f.diagonal[k + 1] -= f.lower[k] * f.upper[k];
}
ProlateFactors factor_shifted(const ProlateMatrix &t, double eigenvalue) {
    ProlateFactors f{t.diagonal, t.offdiagonal, t.offdiagonal, std::vector<double>(t.diagonal.size() - 2),
                     std::vector<bool>(t.offdiagonal.size())};
    for (auto &value : f.diagonal)
        value -= eigenvalue;
    double scale1 = std::abs(f.diagonal[0]) + std::abs(f.upper[0]);
    for (std::size_t k = 0; k < f.upper.size(); ++k)
        factor_step(f, k, scale1);
    return f;
}
double solve_tolerance(const ProlateFactors &f) {
    double maximum = 0;
    for (const auto *row : {&f.diagonal, &f.upper, &f.second})
        for (double value : *row)
            maximum = std::max(maximum, std::abs(value));
    const auto epsilon = std::numeric_limits<double>::epsilon() / 2, tolerance = maximum * epsilon;
    return tolerance == 0 ? epsilon : tolerance;
}
double perturbed_division(double numerator, double diagonal, double tolerance) {
    const auto minimum = std::numeric_limits<double>::min(), large = 1 / minimum;
    double perturb = std::copysign(tolerance, diagonal);
    while (std::abs(diagonal) < 1) {
        const auto absolute = std::abs(diagonal);
        if (absolute < minimum && diagonal != 0 && std::abs(numerator) * minimum <= absolute)
            return (numerator * large) / (diagonal * large);
        if (absolute >= minimum && std::abs(numerator) <= absolute * large)
            break;
        diagonal += perturb;
        perturb *= 2;
    }
    return numerator / diagonal;
}
void forward_substitute(const ProlateFactors &f, std::vector<double> &y) {
    for (std::size_t k = 1; k < y.size(); ++k) {
        if (!f.interchange[k - 1])
            y[k] -= f.lower[k - 1] * y[k - 1];
        else {
            const auto previous = y[k - 1];
            y[k - 1] = y[k];
            y[k] = previous - f.lower[k - 1] * y[k];
        }
    }
}
void solve_shifted(const ProlateFactors &f, std::vector<double> &y) {
    forward_substitute(f, y);
    const auto tolerance = solve_tolerance(f);
    for (std::size_t k = y.size(); k-- > 0;) {
        auto value = y[k];
        if (k + 1 < y.size())
            value -= f.upper[k] * y[k + 1];
        if (k + 2 < y.size())
            value -= f.second[k] * y[k + 2];
        y[k] = perturbed_division(value, f.diagonal[k], tolerance);
    }
}
double max_absolute(std::span<const double> x) {
    double maximum = 0;
    for (double value : x)
        maximum = std::max(maximum, std::abs(value));
    return maximum;
}
double one_norm(const ProlateMatrix &t) {
    double maximum = 0;
    for (std::size_t k = 0; k < t.diagonal.size(); ++k) {
        double sum = std::abs(t.diagonal[k]);
        if (k)
            sum += std::abs(t.offdiagonal[k - 1]);
        if (k < t.offdiagonal.size())
            sum += std::abs(t.offdiagonal[k]);
        maximum = std::max(maximum, sum);
    }
    return maximum;
}
std::vector<double> source_random_vector(std::size_t length) {
    constexpr std::uint64_t multiplier = (494ULL << 36) + (322ULL << 24) + (2508ULL << 12) + 2549ULL,
                            mask = (1ULL << 48) - 1;
    std::uint64_t state = (1ULL << 36) + (1ULL << 24) + (1ULL << 12) + 1;
    std::vector<double> out(length);
    for (auto &value : out) {
        state = (state * multiplier) & mask;
        value = 2 * std::ldexp(static_cast<double>(state), -48) - 1;
    }
    return out;
}
void normalize_eigenvector(std::vector<double> &x) {
    const auto maximum = max_absolute(x);
    double sum = 0;
    for (double value : x)
        sum += (value / maximum) * (value / maximum);
    const auto length = maximum * std::sqrt(sum);
    for (auto &value : x)
        value /= length;
    if (std::accumulate(x.begin(), x.end(), 0.) < 0)
        for (auto &value : x)
            value = -value;
}
void inverse_iteration_step(const ProlateFactors &factors, double norm, std::vector<double> &x) {
    const auto scale = static_cast<double>(x.size()) * norm *
                       std::max(std::numeric_limits<double>::epsilon(), std::abs(factors.diagonal.back())) /
                       max_absolute(x);
    for (auto &value : x)
        value *= scale;
    solve_shifted(factors, x);
}
std::vector<double> principal_eigenvector(const ProlateMatrix &t) {
    const auto eigenvalue = principal_eigenvalue(t), norm = one_norm(t);
    const auto factors = factor_shifted(t, eigenvalue);
    auto x = source_random_vector(t.diagonal.size());
    std::size_t checked = 0;
    const auto criterion = std::sqrt(.1 / static_cast<double>(x.size()));
    for (std::size_t iteration = 0; iteration < 5; ++iteration) {
        inverse_iteration_step(factors, norm, x);
        if (max_absolute(x) >= criterion)
            ++checked;
        if (checked >= 3) {
            normalize_eigenvector(x);
            return x;
        }
    }
    throw WindowError("LinAlgError", "Source principal-eigenvector inverse iteration did not converge");
}
} // namespace
std::vector<double> dpss_window(const Window &w, std::size_t length, std::size_t original) {
    const auto nw = window_number(w, 0, 0);
    if (!std::isfinite(nw) || nw <= 0 || nw >= static_cast<double>(original) / 2)
        throw WindowError("ValueError", "Source DPSS requires 0<NW<M/2");
    auto out = principal_eigenvector(prolate_matrix(length, nw));
    const auto maximum = *std::max_element(out.begin(), out.end());
    for (auto &value : out)
        value /= maximum;
    if (length % 2 == 0) {
        const auto n = static_cast<double>(length), correction = n * n / (n * n + nw);
        for (auto &value : out)
            value *= correction;
    }
    return out;
}
} // namespace mir_librosa_ports::detail
