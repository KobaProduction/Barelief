#include <native_kiss_backend.h>
#include <climits>
#include <cstdio>
#include <cstdlib>

namespace {
using namespace dsp_kernels;
using namespace mir_fourier;
void check(bool condition) {
    if(!condition){std::fputs("MIR native Fourier admission assertion failed\n",stderr);std::abort();}
}
bool unchanged(FourierBackendResources left,FourierBackendResources right) noexcept {
    return left.owned_bytes==right.owned_bytes && left.cold_peak_bytes==right.cold_peak_bytes &&
        left.shared_bytes==right.shared_bytes && left.hot_stack_bytes==right.hot_stack_bytes;
}
void rejected_real_query(const NativeFourierBackendFactory& factory,std::size_t n,FourierBackendTransform transform) {
    FourierBackendResources resources{101,202,303,404};const auto before=resources;
    check(!factory.query({n,transform},resources));check(unchanged(resources,before));
    // Unsafe preparation must reject before allocating a plan or staging arrays.
    check(!factory.prepare_native({n,transform}));
}
void real_allocator_boundary(const NativeFourierBackendFactory& factory,FourierBackendTransform transform) {
    constexpr auto last_safe=std::size_t(INT_MAX/3)*2;
    FourierBackendResources resources;
    check(factory.query({last_safe-2,transform},resources));
    check(factory.query({last_safe,transform},resources));
    check(resources.owned_bytes>0 && resources.owned_bytes==resources.cold_peak_bytes);
    rejected_real_query(factory,last_safe+2,transform);
    rejected_real_query(factory,2000000000,transform);
    rejected_real_query(factory,std::size_t(INT_MAX)-1,transform);
}
void preserved_domains(const NativeFourierBackendFactory& factory) {
    FourierBackendResources resources;
    for(auto transform:{FourierBackendTransform::RealForward,FourierBackendTransform::RealInverse})
        for(auto n:{2u,6u,14u,24000u})check(factory.query({n,transform},resources));
    // The real-only intermediate bound must not narrow complex plan sizing.
    check(factory.query({2000000000,FourierBackendTransform::ComplexForward},resources));
    check(factory.query({std::size_t(INT_MAX),FourierBackendTransform::ComplexForward},resources));
    check(factory.query({std::size_t(INT_MAX),FourierBackendTransform::ComplexInverse},resources));
}
}
int main() {
    auto factory=make_native_kiss_backend(INT_MAX);check(bool(factory));
    real_allocator_boundary(*factory,FourierBackendTransform::RealForward);
    real_allocator_boundary(*factory,FourierBackendTransform::RealInverse);
    preserved_domains(*factory);
    std::puts("MIR native Fourier admission: real allocator boundary and atomic rejection passed; query-only, no large allocations");
}
