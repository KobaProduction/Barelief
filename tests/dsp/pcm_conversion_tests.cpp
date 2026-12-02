#include <dsp_kernels/numeric_convert.h>
#include <array>
#include <cstring>
#include <cstdlib>
#include <iostream>
#include <vector>
namespace {
void check(bool x,const char* text){if(!x){std::cerr<<text<<'\n';std::exit(3);}}
}
namespace {
using namespace signal_contracts;using namespace dsp_kernels;
struct PcmConversionScenario {
 const std::array<std::uint32_t,1> channels{7};NumericContract pcm,normalized;ConversionPolicy policy;PreparedConversion plan;
 const KernelLimits limits{8,1,64,64,64};const FrameLimits frames{1,8,64,1024,256,64};
 std::array<std::byte,8> input{},output{},scratch{};const std::array<PlaneLayout,1> planes{{{0,{0,0}}}};
 NumericView in,reverse;MutableNumericView out,pcm_out;std::uint64_t result=0;
 const std::uint64_t negative_subnormal=0x8000000000000001ULL;
 void packed24(){


    pcm.channel_order=channels;pcm.dtype=DType::Int32;pcm.semantic=Semantic::PCM;
    pcm.representation={StorageEncoding::PackedSigned24LE,24,BitPlacement::LeastSignificant,ChannelLayout::Planar,Normalization::SignedUnit,1};
    normalized=pcm;normalized.dtype=DType::Float64;normalized.representation={};normalized.representation.normalization=Normalization::FloatUnit;
    policy.scaling.mode=ScaleMode::PcmNormalize;


    check(prepare_conversion({pcm,normalized,policy,limits,frames},{true,true,true},plan)==NumericStatus::Ok,"packed24 normalize prepare");


    in={&pcm,input,planes,{1,1},{},{}};out={&normalized,output,planes,{1,1},{},{}};
    input[2]=std::byte{0x80};
    check(convert(plan,in,out,scratch).status==NumericStatus::Ok,"packed24 minimum converts");
    std::memcpy(&result,output.data(),8);check(result==0xbff0000000000000ULL,"packed24 min maps exact-1");
    pcm.representation.encoding=StorageEncoding::FixedLittleEndian; //valid24 in32 canonical LSB
    input[3]=std::byte{0};output.fill(std::byte{0xa5});const auto sentinel=output;
    check(prepare_conversion({pcm,normalized,policy,limits,frames},{true,true,true},plan)==NumericStatus::Ok,"24in32 LSB prepare");
    check(convert(plan,in,out,scratch).status==NumericStatus::InvalidLayout && output==sentinel,"noncanonical LSB sign extension rejected atomically");
    input[3]=std::byte{0xff};check(convert(plan,in,out,scratch).status==NumericStatus::Ok,"canonical LSB sign extension accepted");
    pcm.representation.placement=BitPlacement::MostSignificant;input={std::byte{1},std::byte{0},std::byte{0},std::byte{0x80}};
    check(prepare_conversion({pcm,normalized,policy,limits,frames},{true,true,true},plan)==NumericStatus::Ok,"24in32 MSB prepare");
    check(convert(plan,in,out,scratch).status==NumericStatus::InvalidLayout,"MSB low nonzero bits refused");
    input[0]=std::byte{0};check(convert(plan,in,out,scratch).status==NumericStatus::Ok,"MSB lowzero accepted");
 }
 void unsigned_bias(){
    pcm.dtype=DType::UInt8;pcm.representation={};pcm.representation.normalization=Normalization::UnsignedUnit;
    input.fill(std::byte{0});input[0]=std::byte{128};
    check(prepare_conversion({pcm,normalized,policy,limits,frames},{true,true,true},plan)==NumericStatus::Ok,"biased unsigned PCM prepare");
    check(convert(plan,in,out,scratch).status==NumericStatus::Ok,"unsigned PCM midpoint normalize");
    std::memcpy(&result,output.data(),8);check(result==0,"unsigned silence midpoint maps zero");
    policy.scaling.mode=ScaleMode::PcmDenormalize;policy.precision_loss=PrecisionLoss::AllowDeclared;
    check(prepare_conversion({normalized,pcm,policy,limits,frames},{true,true,true},plan)==NumericStatus::Ok,"unsigned PCM denormalize prepare");
    reverse={&normalized,input,planes,{1,1},{},{}};pcm_out={&pcm,output,planes,{1,1},{},{}};
    const std::uint64_t subnormal=1;std::memcpy(input.data(),&subnormal,8);
    check(convert(plan,reverse,pcm_out,scratch).status==NumericStatus::Ok && output[0]==std::byte{128},"positive minimum subnormal denormalizes to unsigned silence");
    std::memcpy(input.data(),&negative_subnormal,8);
    policy.rounding=Rounding::TowardZero;
    check(prepare_conversion({normalized,pcm,policy,limits,frames},{true,true,true},plan)==NumericStatus::Ok,"unsigned PCM directed denormalize prepare");
    check(convert(plan,reverse,pcm_out,scratch).status==NumericStatus::Ok && output[0]==std::byte{127},"tiny negative plusbias towardzero is127 not128");
 }
 void signed16(){
    pcm.dtype=DType::Int16;pcm.representation={StorageEncoding::FixedBigEndian,0,BitPlacement::LeastSignificant,ChannelLayout::Planar,Normalization::SignedUnit,1};
    policy.scaling.mode=ScaleMode::PcmNormalize;policy.precision_loss=PrecisionLoss::RejectInexact;policy.rounding=Rounding::NearestTiesEven;
    check(prepare_conversion({pcm,normalized,policy,limits,frames},{true,true,true},plan)==NumericStatus::Ok,"bigendian signed16 PCM prepare");
    input.fill(std::byte{0});input[0]=std::byte{0x80};
    check(convert(plan,in,out,scratch).status==NumericStatus::Ok,"bigendian signed16 minimum");std::memcpy(&result,output.data(),8);
    check(result==0xbff0000000000000ULL,"bigendian signed16 exact-1 oracle");
 }
 void unsigned_saturation(){
    policy.scaling.mode=ScaleMode::PcmDenormalize;policy.precision_loss=PrecisionLoss::AllowDeclared;policy.overflow=Overflow::Saturate;
    for(const auto type:{DType::UInt8,DType::UInt16,DType::UInt32,DType::UInt64}) {
        pcm.dtype=type;pcm.representation={};pcm.representation.normalization=Normalization::UnsignedUnit;
        const auto bytes=dtype_descriptor(type)->bytes;
        check(prepare_conversion({normalized,pcm,policy,limits,frames},{true,true,true},plan)==NumericStatus::Ok,"all unsigned PCM widths saturating prepare");
        for(const auto raw:{UINT64_C(0x7fefffffffffffff),UINT64_C(0xffefffffffffffff)}) {
            std::memcpy(input.data(),&raw,8);output.fill(std::byte{0xa5});
            const auto saturated=convert(plan,reverse,pcm_out,scratch);
            check(saturated.status==NumericStatus::Ok && saturated.loss_flags==2,"huge finite PCM obeys saturation policy both signs");
            for(std::size_t i=0;i<bytes;++i)check(output[i]==(raw>>63?std::byte{0}:std::byte{0xff}),"unsigned PCM exact saturation endpoint bytes");
            for(std::size_t i=bytes;i<output.size();++i)check(output[i]==std::byte{0xa5},"saturation preserves output padding");
        }
        policy.overflow=Overflow::Reject;
        check(prepare_conversion({normalized,pcm,policy,limits,frames},{true,true,true},plan)==NumericStatus::Ok,"unsigned PCM overflow reject prepare");
        for(const auto raw:{UINT64_C(0x7fefffffffffffff),UINT64_C(0xffefffffffffffff)}) {
            std::memcpy(input.data(),&raw,8);output.fill(std::byte{0xa5});const auto before=output;
            const auto rejected=convert(plan,reverse,pcm_out,scratch);
            check(rejected.status==NumericStatus::Overflow && rejected.loss_flags==0 && rejected.used_scratch==0 && output==before,"large unsigned PCM Reject unchanged atomic failure");
        }
        policy.overflow=Overflow::Saturate;
    }
 }
 void tiny_precision(){
    pcm.dtype=DType::UInt8;policy.overflow=Overflow::Reject;policy.precision_loss=PrecisionLoss::RejectInexact;
    std::memcpy(input.data(),&negative_subnormal,8);output.fill(std::byte{0xa5});const auto tiny_before=output;
    check(prepare_conversion({normalized,pcm,policy,limits,frames},{true,true,true},plan)==NumericStatus::Ok,"tiny biased PCM strict precision prepare");
    check(convert(plan,reverse,pcm_out,scratch).status==NumericStatus::PrecisionLoss && output==tiny_before,"tiny negative unsigned PCM still rejects inexact atomically");
 }
};
void native_pcm16_vector() {
    constexpr std::size_t count=65536;
    constexpr std::array<std::uint32_t,1> channels{7};
    NumericContract pcm;
    pcm.channel_order=channels;pcm.dtype=DType::Int16;pcm.semantic=Semantic::PCM;
    pcm.clock.sample_rate=36000;
    pcm.shape.rank=Rank::Vector;pcm.shape.axes[0]=Axis::Sample;pcm.shape.extents[0]={count,count};
    pcm.representation.normalization=Normalization::SignedUnit;
    auto normalized=pcm;normalized.dtype=DType::Float32;normalized.representation.normalization=Normalization::FloatUnit;
    ConversionPolicy policy;policy.scaling.mode=ScaleMode::PcmNormalize;
    constexpr KernelLimits limits{count,1,count*8,count*8,count*8};
    constexpr FrameLimits frames{1,count,count*8,1024,256,64};
    PreparedConversion plan;
    check(prepare_conversion({pcm,normalized,policy,limits,frames},{true,true,true},plan)==NumericStatus::Ok,
        "native signed16 vector normalization prepares");
    std::vector<std::int16_t> input(count);
    for(std::size_t i=0;i<count;++i)input[i]=std::int16_t(int(i)-32768);
    std::vector<float> dense(count),strided(count*2,17.f),scratch(count);
    const PlaneLayout in{0,{2,0}},packed{0,{4,0}},gapped{0,{8,0}};
    NumericView source{&pcm,std::as_bytes(std::span(input)),std::span(&in,1),{count,1},{},{}};
    MutableNumericView output{&normalized,std::as_writable_bytes(std::span(dense)),std::span(&packed,1),{count,1},{},{}};
    MutableNumericView reference{&normalized,std::as_writable_bytes(std::span(strided)),std::span(&gapped,1),{count,1},{},{}};
    const auto work=std::as_writable_bytes(std::span(scratch));
    const auto generic=convert(plan,source,reference,work);
    check(generic.status==NumericStatus::Ok && !generic.loss_flags,"reference handles all Int16 values exactly");
    std::memcpy(output.storage.data(),source.storage.data(),source.storage.size());
    source.storage=output.storage.first(source.storage.size());
    const auto packed_result=convert(plan,source,output,work);
    check(packed_result.status==NumericStatus::Ok && packed_result.loss_flags==generic.loss_flags &&
          packed_result.used_scratch==generic.used_scratch,"overlapping packed source is staged before publication");
    for(std::size_t i=0;i<count;++i){
        check(std::bit_cast<std::uint32_t>(dense[i])==std::bit_cast<std::uint32_t>(strided[i*2]) &&
              strided[i*2+1]==17.f,"every normalized Float32 matches the reference and padding is preserved");
    }
}
struct Q15Vector {
    static constexpr std::array<std::uint32_t,1> channels{7};
    static constexpr PlaneLayout packed_input{0,{4,0}},packed_output{0,{2,0}},gapped_output{0,{4,0}};
    static constexpr std::uint16_t sentinel=0x5a5a;
    NumericContract source,target;
    PreparedConversion plan;
    std::array<std::uint32_t,3> samples{};
    std::array<std::uint16_t,3> scratch{},dense{};
    std::array<std::uint16_t,6> gapped{};

    Q15Vector() {
        source.channel_order=channels;source.dtype=DType::Float32;source.semantic=Semantic::PCM;
        source.clock.sample_rate=48000;
        source.shape.rank=Rank::Vector;source.shape.axes[0]=Axis::Sample;source.shape.extents[0]={1,3};
        source.representation.normalization=Normalization::FloatUnit;
        target=source;target.dtype=DType::Int16;target.representation.normalization=Normalization::SignedUnit;
        ConversionPolicy policy;
        policy.scaling.mode=ScaleMode::PcmDenormalize;policy.overflow=Overflow::Saturate;
        policy.precision_loss=PrecisionLoss::AllowDeclared;
        constexpr KernelLimits bounds{3,1,16,16,16};
        constexpr FrameLimits frames{1,3,16,1024,256,64};
        check(prepare_conversion({source,target,policy,bounds,frames},{true,true,true},plan)==NumericStatus::Ok,
            "prepare preset Float32 to signed Q15");
    }
    NumericResult convert_samples(std::size_t count,bool strided) noexcept {
        const auto work=std::as_writable_bytes(std::span(scratch));
        const NumericView in{&source,std::as_bytes(std::span(samples)),std::span(&packed_input,1),{count,1},{},{}};
        const auto out=strided?std::as_writable_bytes(std::span<std::uint16_t>(gapped)):
            std::as_writable_bytes(std::span<std::uint16_t>(dense));
        MutableNumericView destination{&target,out,std::span(strided?&gapped_output:&packed_output,1),{count,1},{},{}};
        return convert(plan,in,destination,work);
    }
};
struct Q15Expected {std::uint32_t bits;std::int16_t sample;std::uint32_t loss;};
void check_q15_value(Q15Vector& conversion,Q15Expected oracle) {
    conversion.samples[0]=oracle.bits;
    conversion.dense.fill(Q15Vector::sentinel);conversion.gapped.fill(Q15Vector::sentinel);
    const auto dense=conversion.convert_samples(1,false),reference=conversion.convert_samples(1,true);
    check(dense.status==NumericStatus::Ok && reference.status==NumericStatus::Ok &&
          dense.used_scratch==2 && dense.used_scratch==reference.used_scratch &&
          dense.required_scratch==reference.required_scratch &&
          dense.loss_flags==oracle.loss && dense.loss_flags==reference.loss_flags,
          "dense Q15 uses the same result metadata and exact loss flags as strided conversion");
    check(conversion.dense[0]==std::uint16_t(oracle.sample) && conversion.dense[0]==conversion.gapped[0] &&
          conversion.dense[1]==Q15Vector::sentinel && conversion.gapped[1]==Q15Vector::sentinel,
          "dense Q15 matches the signed result oracle and only publishes valid samples");
}
void check_q15_rejection(Q15Vector& conversion,std::uint32_t bits) {
    conversion.samples={0x37800000u,bits,0x3f800000u};
    conversion.dense.fill(Q15Vector::sentinel);conversion.gapped.fill(Q15Vector::sentinel);
    const auto dense_before=conversion.dense;
    const auto gapped_before=conversion.gapped;
    const auto dense=conversion.convert_samples(3,false),reference=conversion.convert_samples(3,true);
    check(dense.status==NumericStatus::NonFiniteInput && dense.status==reference.status &&
          dense.error_plane==0 && dense.error_plane==reference.error_plane &&
          dense.error_element==1 && dense.error_element==reference.error_element &&
          !dense.used_scratch && !dense.loss_flags && dense.required_scratch==reference.required_scratch &&
          conversion.dense==dense_before && conversion.gapped==gapped_before,
          "first nonfinite Q15 sample rejects the entire frame, with its index and no published loss");
}
void native_float32_to_q15_vector() {
    constexpr auto rounded=std::uint32_t(LossFlag::Rounded),saturated=std::uint32_t(LossFlag::Saturated);
    const auto bits=[](float sample){return std::bit_cast<std::uint32_t>(sample);};
    const auto cases=std::to_array<Q15Expected>({
        {0,0,0},{0x80000000u,0,0},
        {0x00000001u,0,rounded},{0x80000001u,0,rounded},{0x007fffffu,0,rounded},{0x807fffffu,0,rounded},
        {0x00800000u,0,rounded},{0x80800000u,0,rounded},
        {bits(0x1p-16f)-1,0,rounded},{bits(0x1p-16f),0,rounded},{bits(0x1p-16f)+1,1,rounded},
        {bits(-0x1p-16f)-1,0,rounded},{bits(-0x1p-16f),0,rounded},{bits(-0x1p-16f)+1,-1,rounded},
        {bits(0x1.8p-15f),2,rounded},{bits(-0x1.8p-15f),-2,rounded},
        {bits(0x1.4p-14f),2,rounded},{bits(-0x1.4p-14f),-2,rounded},
        {bits(0.5f),16384,0},{bits(-0.5f),-16384,0},
        {bits(1.f-0x1p-15f),32767,0},{bits(1.f-0x1p-16f)-1,32767,rounded},
        {bits(1.f-0x1p-16f),32767,saturated},{bits(1.f),32767,saturated},
        {bits(-1.f),-32768,0},{bits(-1.f-0x1p-16f),-32768,rounded},
        {bits(-1.f-0x1p-16f)+1,-32768,saturated},{bits(-2.f),-32768,saturated},
        {0x7f7fffffu,32767,saturated},{0xff7fffffu,-32768,saturated}
    });
    Q15Vector conversion;
    for (const auto& value:cases)check_q15_value(conversion,value);
    for (const auto value:{0x7f800000u,0xff800000u,0x7fc00000u,0xff800001u})check_q15_rejection(conversion,value);
}
}
int main(){PcmConversionScenario scenario;scenario.packed24();scenario.unsigned_bias();scenario.signed16();scenario.unsigned_saturation();scenario.tiny_precision();native_pcm16_vector();native_float32_to_q15_vector();    std::cout<<"PCM exact conversion oracles passed\n";
}
