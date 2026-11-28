#pragma once
#include <cstddef>
#include <memory>
#include <span>
#include <string_view>

namespace dsp_kernels {
enum class FourierBackendTransform {RealForward=0,RealInverse=1,ComplexForward=2,ComplexInverse=3};
// FlexibleHalfSpectrum permits odd real lengths and N=1. Existing providers
// keep the even-only request unless a caller explicitly requests this layout.
enum class FourierRealPacking {EvenHalfSpectrum,FlexibleHalfSpectrum};
struct FourierBackendRequest {
    std::size_t samples=0;
    FourierBackendTransform transform=FourierBackendTransform::RealForward;
    FourierRealPacking real_packing=FourierRealPacking::EvenHalfSpectrum;
    bool operator==(const FourierBackendRequest&) const = default;
};
struct FourierBackendResources {
    // Dynamic payload including the heap-allocated backend object, aligned
    // plans and all staging. The inline owner and allocator bookkeeping are excluded.
    std::size_t owned_bytes=0,cold_peak_bytes=0,shared_bytes=0,hot_stack_bytes=0;
};
// Forward transforms are unnormalized. Inverses include exactly one 1/N.
// Real transforms use 2*(N/2+1) interleaved values on the spectral side.
// EvenHalfSpectrum requires even N. Complex transforms use 2*N values.
// Real inverse DC and, for even N, Nyquist must have zero imaginary parts.
bool fourier_backend_sizes(FourierBackendRequest,std::size_t& input,std::size_t& output) noexcept;
// Size and disjointness for explicit IEEE paths. Sample and endpoint
// policies are validated separately by the selected provider.
bool fourier_backend_call_buffers_valid(FourierBackendRequest,std::span<const float>,std::span<float>) noexcept;
bool fourier_backend_call_buffers_valid(FourierBackendRequest,std::span<const double>,std::span<double>) noexcept;
// Providers validate the entire request before publishing any caller output.
// Spans must be finite, correctly sized and disjoint. No input is retained.
bool fourier_backend_call_valid(FourierBackendRequest,std::span<const float>,std::span<float>) noexcept;
bool fourier_backend_call_valid(FourierBackendRequest,std::span<const double>,std::span<double>) noexcept;
class FourierBackend {
public:
    virtual ~FourierBackend()=default;
    virtual bool process(std::span<const float>,std::span<float>) noexcept=0;
    virtual bool process(std::span<const double>,std::span<double>) noexcept {return false;}
    // Explicit optional raw IEEE capability. Ordinary process remains finite-only.
    virtual bool supports_ieee() const noexcept {return false;}
    virtual bool process_ieee(std::span<const float>,std::span<float>) noexcept {return false;}
    virtual bool supports_ieee64() const noexcept {return false;}
    virtual bool process_ieee(std::span<const double>,std::span<double>) noexcept {return false;}
    virtual FourierBackendResources resources() const noexcept=0;
    // Cold, independent copy of the owned plan; no borrowed factory or shared
    // mutable scratch. Raw transforms have no semantic inter-call history.
    virtual std::unique_ptr<FourierBackend> clone() const=0;
};
class FourierBackendFactory {
public:
    // Total simultaneous computing participants, including the caller. Unknown
    // providers are excluded from bounded parallel profiles until declared.
    virtual std::size_t execution_participants() const noexcept {return 0;}
    // True only when a separately prepared instance may be used/destroyed by
    // any worker; this does not permit sharing mutable plans across invocations.
    virtual bool execution_any_worker() const noexcept {return false;}
    virtual bool supports_ieee() const noexcept {return false;}
    virtual ~FourierBackendFactory()=default;
    // Stable numerical profile identity; equal IDs assert equal native math.
    // Unknown/empty IDs may execute but cannot authorize semantic state transfer.
    virtual const char* id() const noexcept=0;
    // No allocation. Cold peak excludes a previously retained owner, which the
    // runtime charges separately. Shared/stack storage is reported separately.
    virtual bool query(FourierBackendRequest,FourierBackendResources&) const noexcept=0;
    virtual std::unique_ptr<FourierBackend> prepare(FourierBackendRequest) const=0;
    // Native Float64 uses the same geometry and packing. Factories opt in.
    virtual bool query64(FourierBackendRequest,FourierBackendResources&) const noexcept {return false;}
    virtual std::unique_ptr<FourierBackend> prepare64(FourierBackendRequest) const {return {};}
};
// Pinned desktop Float64 real FFTPACK plan. The provider refuses preparation
// on builds that omit the required desktop numerical support.
const FourierBackendFactory& pocketfft_reference_backend() noexcept;
// Optional numerical adapter owner. The factory is borrowed only while calling
// query/prepare; cold copies use the owned backend's clone(). Moves are cheap.
class PreparedFourierBackend {
public:
    PreparedFourierBackend()=default;
    PreparedFourierBackend(const PreparedFourierBackend&);
    PreparedFourierBackend& operator=(const PreparedFourierBackend&);
    PreparedFourierBackend(PreparedFourierBackend&&) noexcept=default;
    PreparedFourierBackend& operator=(PreparedFourierBackend&&) noexcept=default;
    // Preparation invalidates any previous owner before querying. Processing
    // failures leave caller output unchanged; cold copy assignment is strong.
    bool prepare(FourierBackendRequest,const FourierBackendFactory&);
    static bool query(FourierBackendRequest,const FourierBackendFactory&,FourierBackendResources&) noexcept;
    bool process(std::span<const float>,std::span<float>) noexcept;
    // Complex Float32 providers also accept separate real/imaginary lanes.
    // An empty imaginary lane denotes zeros. Caller supplies 2*N staging
    // values disjoint from both lanes and the interleaved output.
    bool process_split(std::span<const float> real,std::span<const float> imaginary,
                       std::span<float> staging,std::span<float> output) noexcept;
    bool prepare64(FourierBackendRequest,const FourierBackendFactory&);
    static bool query64(FourierBackendRequest,const FourierBackendFactory&,FourierBackendResources&) noexcept;
    bool process(std::span<const double>,std::span<double>) noexcept;
    bool supports_ieee() const noexcept {return backend_ && !float64_ && backend_->supports_ieee();}
    bool supports_ieee64() const noexcept {return backend_ && float64_ && backend_->supports_ieee64();}
    bool process_ieee(std::span<const double> in,std::span<double> out) noexcept {
        return supports_ieee64() && backend_->process_ieee(in,out);
    }
    bool process_ieee(std::span<const float> in,std::span<float> out) noexcept {return supports_ieee() && backend_->process_ieee(in,out);}
    bool ready() const noexcept {return bool(backend_);}
    bool state_compatible(const PreparedFourierBackend&) const noexcept;
    std::string_view profile_id() const noexcept {return profile_id_bytes_?std::string_view(profile_id_.get(),profile_id_bytes_-1):std::string_view{};}
    FourierBackendResources resources() const noexcept;
    std::size_t workspace_bytes() const noexcept {return resources().owned_bytes;}
private:
    void clear() noexcept;
    static bool query_precision(FourierBackendRequest,const FourierBackendFactory&,bool float64,FourierBackendResources&) noexcept;
    bool prepare_precision(FourierBackendRequest,const FourierBackendFactory&,bool float64);
    bool configure(FourierBackendRequest,const FourierBackendFactory&,bool float64,FourierBackendResources);
    std::unique_ptr<FourierBackend> backend_;
    std::unique_ptr<char[]> profile_id_;
    std::size_t profile_id_bytes_=0;
    FourierBackendRequest request_;
    bool float64_=false;
};
}
