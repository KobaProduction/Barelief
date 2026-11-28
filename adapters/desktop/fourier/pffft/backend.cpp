// SPDX-License-Identifier: BSD-3-Clause AND LGPL-2.1-or-later
#include "pffft_backend.h"
#include "real_plan.h"
#include <algorithm>
#include <type_traits>

namespace desktop_fourier {
namespace {
using namespace dsp_kernels;
using pffft_detail::RealPlan;

constexpr std::size_t maximum_samples = 1u << 17;

bool supported(FourierBackendRequest request) noexcept {
    using Kind = FourierBackendTransform;
    return request.samples <= maximum_samples && pffft_detail::supported_size(request.samples) &&
           (request.transform == Kind::RealForward || request.transform == Kind::RealInverse);
}

std::size_t output_size(FourierBackendRequest request) noexcept {
    return request.samples + (request.transform == FourierBackendTransform::RealForward ? 2 : 0);
}

template <class T> class Backend final : public FourierBackend {
    FourierBackendRequest request_;
    RealPlan<T> plan_;
    std::vector<T> staged_;

    bool execute(std::span<const T> input, std::span<T> output) noexcept {
        if (!fourier_backend_call_valid(request_, input, output))
            return false;
        if (request_.transform == FourierBackendTransform::RealForward)
            plan_.forward(input, staged_);
        else
            plan_.inverse(input, staged_);
        if (!std::all_of(staged_.begin(), staged_.end(), [](T value) { return std::isfinite(value); }))
            return false;
        std::copy(staged_.begin(), staged_.end(), output.begin());
        return true;
    }

  public:
    explicit Backend(FourierBackendRequest request)
        : request_(request), plan_(request.samples), staged_(output_size(request)) {}

    static FourierBackendResources storage(FourierBackendRequest request) noexcept {
        const auto owned =
            sizeof(Backend) + RealPlan<T>::payload_bytes(request.samples) + output_size(request) * sizeof(T);
        // Factorization may briefly retain the old and new factor arrays.
        return {owned, owned + RealPlan<T>::factor_capacity * sizeof(int), 0, 16384};
    }

    bool process(std::span<const float> input, std::span<float> output) noexcept override {
        if constexpr (std::is_same_v<T, float>)
            return execute(input, output);
        return false;
    }
    bool process(std::span<const double> input, std::span<double> output) noexcept override {
        if constexpr (std::is_same_v<T, double>)
            return execute(input, output);
        return false;
    }
    FourierBackendResources resources() const noexcept override {
        const auto owned = sizeof(Backend) + plan_.owned_bytes() + staged_.capacity() * sizeof(T);
        return {owned, owned + RealPlan<T>::factor_capacity * sizeof(int), 0, 16384};
    }
    std::unique_ptr<FourierBackend> clone() const override {
        return std::make_unique<Backend>(request_);
    }
};

template <class T> bool query_typed(FourierBackendRequest request, FourierBackendResources &resources) noexcept {
    if (!supported(request))
        return false;
    resources = Backend<T>::storage(request);
    return true;
}

template <class T> std::unique_ptr<FourierBackend> prepare_typed(FourierBackendRequest request) {
    if (!supported(request))
        return {};
    return std::make_unique<Backend<T>>(request);
}

class Factory final : public FourierBackendFactory {
  public:
    std::size_t execution_participants() const noexcept override {return 1;}
    bool execution_any_worker() const noexcept override {return true;}
    const char *id() const noexcept override {
        return "pffft_soxr_483453_scalar";
    }
    bool query(FourierBackendRequest request, FourierBackendResources &resources) const noexcept override {
        return query_typed<float>(request, resources);
    }
    std::unique_ptr<FourierBackend> prepare(FourierBackendRequest request) const override {
        return prepare_typed<float>(request);
    }
    bool query64(FourierBackendRequest request, FourierBackendResources &resources) const noexcept override {
        return query_typed<double>(request, resources);
    }
    std::unique_ptr<FourierBackend> prepare64(FourierBackendRequest request) const override {
        return prepare_typed<double>(request);
    }
};
} // namespace

const dsp_kernels::FourierBackendFactory &pffft_backend_factory() noexcept {
    static const Factory factory;
    return factory;
}
} // namespace desktop_fourier
