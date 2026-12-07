#include <signal_contracts/frame.h>
#include <signal_contracts/time_bounds.h>
#include <signal_contracts/window_timing.h>
// Qt's default slots keyword expands away. Public portable headers must retain
// the caller-supplied pool capacity when included after QObject as well.
#define slots
#include <signal_contracts/buffer_pool.h>
#undef slots
#include <array>
#include <bit>
#include <cassert>
#include <cfenv>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#if defined(__SSE__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 1)
#include <xmmintrin.h>
#endif
using namespace signal_contracts;

namespace {
void descriptor_and_scalar_contracts() {
    assert(frame_descriptor(FrameType::PCM)->stereo && !frame_descriptor(FrameType::Mel)->stereo);
    assert(!frame_descriptor(static_cast<FrameType>(-1)) && !frame_descriptor(static_cast<FrameType>(99)));
    FrameView wrong_type;wrong_type.type=static_cast<FrameType>(99);
    wrong_type.metadata.available=false;
    assert(validate(wrong_type)==Status::invalid_argument);
    FrameView scalar;std::array<float,1> zero{};
    scalar.type=FrameType::Scalar;scalar.metadata.sample_rate=48000;scalar.metadata.sequence=1;scalar.values=zero;
    assert(validate(scalar)==Status::ok);
    scalar.left=zero;assert(validate(scalar)==Status::invalid_argument);scalar.left={};
    scalar.metadata.bands=1;assert(validate(scalar)==Status::invalid_argument);scalar.metadata.bands=0;
    zero[0]=std::numeric_limits<float>::infinity();assert(validate(scalar)==Status::invalid_argument);
    for(const auto& descriptor:frame_descriptors())
        assert(frame_descriptor(descriptor.type)==&descriptor && data_shape(descriptor.type)==descriptor.shape && type_id(descriptor.type)==descriptor.id);
}
void mel_contracts() {
    std::array<float,6> data{1,2,3,4,5,6};
    FrameView frame;frame.type=FrameType::Mel;frame.metadata.sample_rate=48000;
    frame.metadata.sequence=1;frame.metadata.bands=3;frame.values=std::span(data).first(3);
    assert(validate(frame)==Status::ok);
    frame.history.frames=1;assert(validate(frame)==Status::invalid_argument);frame.history={};
    auto mel=contract(frame),pcm=mel;pcm.type=FrameType::PCM;
    assert(!compatible(mel,pcm));pcm=mel;pcm.sample_rate=44100;assert(!compatible(mel,pcm));
    frame.values=std::span(data);assert(validate(frame)==Status::invalid_argument);
}
FrameView history_frame(std::array<float,6>& data) {
    FrameView frame;frame.type=FrameType::History;
    frame.metadata.sample_rate=48000;frame.metadata.sequence=1;
    frame.metadata.bands=3;frame.metadata.history_capacity=2;
    frame.history={data,3,2,2,1};
    return frame;
}
void history_ring_contracts() {
    std::array<float,6> data{1,2,3,4,5,6};
    auto frame=history_frame(data);
    assert(validate(frame)==Status::ok);
    assert(frame.history.row(0)[0]==4 && frame.history.row(1)[0]==1);
    std::array<float,3> newest_zero{};
    const auto original_contract=contract(frame);
    frame.history.newest_override=newest_zero;
    assert(validate(frame)==Status::ok && contract(frame)==original_contract);
    assert(frame.history.row(0)[0]==4 && frame.history.row(1)[0]==0 && data[0]==1);
    frame.history.newest_override=std::span(newest_zero).first(1);
    assert(validate(frame)==Status::invalid_argument);
    frame.history.newest_override=newest_zero;newest_zero[1]=std::numeric_limits<float>::quiet_NaN();
    assert(validate(frame)==Status::invalid_argument);
}
void unavailable_history_contracts() {
    std::array<float,6> data{1,2,3,4,5,6};
    auto frame=history_frame(data);
    frame.history.oldest=2;assert(validate(frame)==Status::invalid_argument);
    frame.history={};frame.metadata.available=false;frame.metadata.sequence=0;
    assert(validate(frame)==Status::unavailable);
    frame.values=std::span(data).first(1);assert(validate(frame)==Status::invalid_argument);
}
void pool_reference_counting() {
    std::array<std::byte,32> storage{};std::array<BufferSlot,2> slots{};
    BufferPool pool(storage,slots,16);BufferHandle first,second;
    assert(pool.acquire(17,first)==Status::buffer_too_small);
    assert(pool.acquire(16,first)==Status::ok);first.bytes()[0]=std::byte{42};
    auto retained=first;first.reset();assert(retained.bytes()[0]==std::byte{42});
    assert(pool.acquire(8,second)==Status::ok);BufferHandle blocked;
    assert(pool.acquire(1,blocked)==Status::exhausted);
    retained.reset();assert(pool.acquire(1,blocked)==Status::ok);
    assert(pool.in_use()==2);second.reset();blocked.reset();assert(pool.in_use()==0);
}
void retained_history_owns_source() {
    alignas(float) std::array<std::byte,256> storage{};std::array<BufferSlot,2> slots{};
    BufferPool pool(storage,slots,128);RetainedFrame queued;
    {
        std::string id="transient-id";
        std::array<float,6> original{1,2,3,4,5,6};
        FrameView source=history_frame(original);source.metadata.sequence=42;
        source.metadata.history_capacity=3;
        std::array<float,3> override_row{};
        source.metadata.stream_id=id;source.history.newest_override=override_row;
        assert(retain(source,pool,queued)==Status::ok);
        original.fill(-99);override_row.fill(-99);id.assign(id.size(),'x');
    }
    assert(queued.view.metadata.stream_id=="transient-id" && queued.view.history.row(0)[0]==4);
    assert(queued.view.history.row(1)[0]==0 && validate(queued.view)==Status::ok);
    assert(queued.view.history.newest_override.empty());
    auto copy=queued;queued={};
    assert(copy.view.history.row(0)[2]==6 && copy.view.metadata.sequence==42);
    assert(pool.in_use()==1);copy={};assert(pool.in_use()==0);
}
void malformed_history_never_reaches_retain() {
    alignas(float) std::array<std::byte,256> storage{};std::array<BufferSlot,2> slots{};
    BufferPool pool(storage,slots,128);RetainedFrame queued;
    std::array<float,6> data{1,2,3,4,5,6};std::array<float,3> zero{};
    FrameView malformed;malformed.type=FrameType::Mel;malformed.metadata.sequence=1;
    malformed.metadata.sample_rate=48000;malformed.values=std::span(data).first(3);
    for(auto member:{&HistoryView::frames,&HistoryView::bands,&HistoryView::capacity,&HistoryView::oldest}) {
        malformed.history={};malformed.history.*member=1;
        assert(validate(malformed)==Status::invalid_argument);
        assert(retain(malformed,pool,queued)==Status::invalid_argument && !queued.buffer);
        assert(pool.in_use()==0);
    }
    malformed.history={};malformed.history.newest_override=zero;
    assert(validate(malformed)==Status::invalid_argument);
    assert(retain(malformed,pool,queued)==Status::invalid_argument && !queued.buffer);
    malformed.metadata.available=false;malformed.metadata.sequence=0;malformed.values={};
    assert(validate(malformed)==Status::invalid_argument);
    FrameView empty_marker;empty_marker.metadata.available=false;
    assert(retain(empty_marker,pool,queued)==Status::ok && !queued.view.metadata.available);
    assert(validate(queued.view)==Status::unavailable);
}
void opaque_packet_contract() {
    std::array<std::uint8_t,44> opaque{};FrameView packet;
    packet.type=FrameType::WledPacket;packet.packet=opaque;packet.metadata.sequence=1;
    packet.metadata.sample_rate=48000;
    assert(validate(packet)==Status::ok);
    packet.packet=std::span(opaque).first(43);assert(validate(packet)==Status::invalid_argument);
}
void zero_history_rows_survive_retention() {
    alignas(float) std::array<std::byte,256> storage{};std::array<BufferSlot,2> slots{};
    BufferPool pool(storage,slots,128);RetainedFrame queued;
    std::array<float,6> values{1,2,3,4,5,6};std::array<float,2> zero{};
    std::array<std::uint8_t,4> mask{0,1,0,1};
    FrameView frame;frame.type=FrameType::History;frame.metadata.sample_rate=48000;
    frame.metadata.sequence=1;frame.metadata.bands=2;frame.metadata.history_capacity=4;
    frame.history={values,2,3,3,1,{},mask,zero,1};
    assert(validate(frame)==Status::ok && frame.history.row(0)[0]==0 && frame.history.row(1)[0]==5 && frame.history.row(2)[0]==0);
    assert(retain(frame,pool,queued)==Status::ok);
    assert(queued.view.history.row(0)[0]==0 && queued.view.history.row(1)[0]==5 && queued.view.history.zero_rows.empty());
    queued={};frame.history.zero_oldest=4;assert(validate(frame)==Status::invalid_argument);
    frame.history.zero_oldest=1;mask[0]=2;assert(validate(frame)==Status::invalid_argument);mask[0]=0;
    zero[0]=1;assert(validate(frame)==Status::invalid_argument);zero[0]=0;
    frame.type=FrameType::Mel;assert(validate(frame)==Status::invalid_argument);
}

#if defined(__SSE__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 1)
unsigned sse_rounding(int mode) {
    switch(mode) {
    case FE_DOWNWARD:return _MM_ROUND_DOWN;
    case FE_UPWARD:return _MM_ROUND_UP;
    case FE_TOWARDZERO:return _MM_ROUND_TOWARD_ZERO;
    default:return _MM_ROUND_NEAREST;
    }
}
#endif

class FloatingEnvironment {
    std::fenv_t saved_{};
    int rounding_=std::fegetround();
#if defined(__SSE__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 1)
    unsigned mxcsr_=_mm_getcsr();
#endif
public:
    FloatingEnvironment() {
        const auto captured=std::fegetenv(&saved_);
        assert(captured==0 && rounding_!=-1);
    }
    FloatingEnvironment(const FloatingEnvironment&)=delete;
    FloatingEnvironment& operator=(const FloatingEnvironment&)=delete;
    ~FloatingEnvironment() {
        const auto cleared=std::feclearexcept(FE_ALL_EXCEPT);
        const auto restored=std::fesetenv(&saved_);
        const auto selected=std::fesetround(rounding_);
#if defined(__SSE__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 1)
        _mm_setcsr(mxcsr_);
        assert(_mm_getcsr()==mxcsr_);
#endif
        assert(cleared==0 && restored==0 && selected==0 && std::fegetround()==rounding_);
    }
};

void select_rounding(int mode) {
    const auto selected=std::fesetround(mode);
    assert(selected==0 && std::fegetround()==mode);
#if defined(__SSE__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 1)
    assert(_MM_GET_ROUNDING_MODE()==sse_rounding(mode));
    std::cout<<"time bounds rounding="<<mode<<" actual_mxcsr="<<_mm_getcsr()<<'\n';
#else
    std::cout<<"time bounds rounding="<<mode<<"; MXCSR is not applicable\n";
#endif
}

void exact_bounds(const std::optional<TimeBounds>& actual,double expected) {
    assert(actual && actual->lower==expected && actual->upper==expected);
}

void covers_bounds(const std::optional<TimeBounds>& actual,TimeBounds expected) {
    assert(actual && valid_time_bounds(*actual));
    assert(actual->lower<=expected.lower && actual->upper>=expected.upper);
}

void structural_time_endpoints() {
    for(const auto bits:{UINT64_C(1),UINT64_C(0x8000000000000001)}) {
        const auto subnormal=std::bit_cast<double>(bits);
        assert(!point_time_bounds(subnormal) && !valid_time_bounds({subnormal,subnormal}));
        assert(!add_time_bounds({subnormal,subnormal},{1,1}));
    }
    for(const auto value:{0.,-0.,std::numeric_limits<double>::min(),-std::numeric_limits<double>::min()})
        exact_bounds(point_time_bounds(value),value);
    assert(!point_time_bounds(std::numeric_limits<double>::infinity()));
    assert(!point_time_bounds(std::numeric_limits<double>::quiet_NaN()));
    assert(!valid_time_bounds({2,1}));
}

void finite_doubling_boundaries() {
    constexpr auto maximum=std::numeric_limits<double>::max();
    constexpr auto half=std::bit_cast<double>(UINT64_C(0x7fdfffffffffffff));
    constexpr auto above=std::bit_cast<double>(UINT64_C(0x7fe0000000000000));
    for(const auto sign:{1.,-1.}) {
        assert(!add_time_bounds({sign*maximum,sign*maximum},{sign*maximum,sign*maximum}));
        assert(!add_time_bounds({sign*above,sign*above},{sign*above,sign*above}));
        exact_bounds(add_time_bounds({sign*half,sign*half},{sign*half,sign*half}),sign*maximum);
    }
    exact_bounds(add_time_bounds({maximum,maximum},{-maximum,-maximum}),0);
}

void underflow_is_not_known_zero() {
    constexpr auto normal=std::bit_cast<double>(UINT64_C(0x0010000000000000));
    // Construct the adjacent NORMAL structurally: DAZ could erase N+min_subnormal.
    constexpr auto adjacent=std::bit_cast<double>(UINT64_C(0x0010000000000001));
    assert(!multiply_time_bounds({normal,normal},{.5,.5}));
    assert(!divide_time_bounds({normal,normal},{2,2}));
    assert(!subtract_time_bounds({adjacent,adjacent},{normal,normal}));
    exact_bounds(add_time_bounds({0,0},{normal,normal}),normal);
    exact_bounds(multiply_time_bounds({1,1},{normal,normal}),normal);
    exact_bounds(divide_time_bounds({normal,normal},{normal,normal}),1);
    exact_bounds(subtract_time_bounds({normal,normal},{normal,normal}),0);
}

void interval_arithmetic_encloses_decision_boundaries() {
    // Decimal oracle endpoints carry their conversion error into the input bounds.
    const TimeBounds publication{std::nextafter(1.79,-INFINITY),std::nextafter(1.83,INFINITY)};
    const TimeBounds support{std::nextafter(.495,-INFINITY),std::nextafter(.505,INFINITY)};
    const TimeBounds target{std::nextafter(1.998,-INFINITY),std::nextafter(2.002,INFINITY)};
    const auto age=subtract_time_bounds(publication,support);
    const auto lead=subtract_time_bounds(target,publication);
    covers_bounds(age,{1.285,1.335});covers_bounds(lead,{.168,.212});
    assert(age->lower<1.30 && age->upper>1.30);
    assert(lead->lower<.17 && lead->upper>.17);
    covers_bounds(multiply_time_bounds({-2,3},{4,5}),{-10,15});
    covers_bounds(divide_time_bounds({-2,3},{2,4}),{-1,1.5});
    assert(!divide_time_bounds({1,1},{-1,1}));
    assert(!widen_time_bounds({1,1},-1));
    assert(!widen_time_bounds({1,1},std::numeric_limits<double>::infinity()));
    exact_bounds(widen_time_bounds({0,0},0),0);
}

void integer_origin_preserves_adjacent_nanoseconds() {
    constexpr auto origin=UINT64_C(9007199254740992);
    const auto positive=nanoseconds_from_origin(origin+1,origin);
    const auto negative=nanoseconds_from_origin(origin,origin+1);
    // Adjacent binary64 values bracketing the exact rational 1/1000000000.
    constexpr auto lower=std::bit_cast<double>(UINT64_C(0x3e112e0be826d694));
    constexpr auto upper=std::bit_cast<double>(UINT64_C(0x3e112e0be826d695));
    assert(positive && negative && positive->value>0 && negative->value<0);
    covers_bounds(positive->bounds,{lower,upper});
    covers_bounds(negative->bounds,{-upper,-lower});
    const auto zero=nanoseconds_from_origin(origin,origin);
    assert(zero && zero->value==0);exact_bounds(zero->bounds,0);
    assert(!unsigned_ratio_seconds(1,0) && !signed_ratio_seconds(-1,0));
}

void signed_integer_extrema_remain_bounded() {
    constexpr auto smallest=std::numeric_limits<std::int64_t>::min();
    constexpr auto largest=std::numeric_limits<std::int64_t>::max();
    const auto positive=sample_time_from_origin(largest,smallest,1);
    const auto negative=sample_time_from_origin(smallest,largest,1);
    assert(positive && negative && positive->value>0 && negative->value<0);
    covers_bounds(positive->bounds,{0x1.fffffffffffffp63,0x1p64});
    covers_bounds(negative->bounds,{-0x1p64,-0x1.fffffffffffffp63});
    const auto exact=signed_ratio_seconds(smallest,1);
    assert(exact && exact->value==-0x1p63);exact_bounds(exact->bounds,-0x1p63);
    assert(!sample_time_from_origin(1,0,0));
}

void bounded_time_in_each_rounding_mode() {
    assert(time_bounds_supported() && "time bounds require the declared finite binary64 domain");
    FloatingEnvironment environment;
    for(const auto mode:{FE_TONEAREST,FE_DOWNWARD,FE_UPWARD,FE_TOWARDZERO}) {
        select_rounding(mode);
        structural_time_endpoints();finite_doubling_boundaries();underflow_is_not_known_zero();
        interval_arithmetic_encloses_decision_boundaries();
        integer_origin_preserves_adjacent_nanoseconds();signed_integer_extrema_remain_bounded();
    }
    std::cout<<"FTZ/DAZ controls were not toggled; no toggled-mode coverage is claimed\n";
}

FrameStamp content_window(std::int64_t begin=0) {
    FrameStamp stamp;
    stamp.has_sample_interval=true;stamp.sample_begin=begin;stamp.sample_count=4096;
    stamp.latency_seconds={0,1};
    return stamp;
}

void check_content_time(const WindowContentTiming& actual,const std::array<double,3>& expected) {
    assert(actual.available() && actual.bounds_known);
    const std::array values{actual.start_s,actual.center_s,actual.end_s};
    const std::array bounds{actual.start_bounds,actual.center_bounds,actual.end_bounds};
    for(std::size_t index=0;index<values.size();++index) {
        assert(std::abs(values[index]-expected[index])<1e-14);
        covers_bounds(bounds[index],{expected[index],expected[index]});
        assert(bounds[index].lower<=values[index] && values[index]<=bounds[index].upper);
    }
}

void real_window_center_and_confirmation_end() {
    const WindowTimingOrigin origin{0,0,0.};
    check_content_time(window_content_time(content_window(18000),36000,{},origin),
        {.5,.5568888888888889,.6137777777777778});
    check_content_time(window_content_time(content_window(19800),36000,{},origin),
        {.55,.6068888888888889,.6637777777777778});
}

void window_origin_is_removed_before_conversion() {
    constexpr std::int64_t sample=INT64_C(9007199254740992);
    const WindowTimingOrigin origin{sample,.5,0.};
    check_content_time(window_content_time(content_window(sample+1),36000,{},origin),
        {.5000277777777778,.5569166666666667,.6138055555555556});
    check_content_time(window_content_time(content_window(sample-1),36000,{},origin),
        {.4999722222222222,.5568611111111111,.61375});
}

void window_error_presence_is_not_a_known_zero() {
    const auto stamp=content_window();
    const auto unknown=window_content_time(stamp,36000,{},WindowTimingOrigin{0,0,std::nullopt});
    assert(unknown.available() && !unknown.bounds_known);
    assert(std::abs(unknown.center_s-.05688888888888889)<1e-14);
    const auto known=window_content_time(stamp,36000,{},WindowTimingOrigin{0,0,0.});
    check_content_time(known,{0,.05688888888888889,.11377777777777778});
    const auto uncertain=window_content_time(stamp,36000,{},WindowTimingOrigin{0,0,.002});
    assert(uncertain.available() && uncertain.bounds_known && uncertain.center_s==known.center_s);
    covers_bounds(uncertain.center_bounds,{.05488888888888889,.05888888888888889});
    for(const auto error:{-1.,std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN()})
        assert(window_content_time(stamp,36000,{},WindowTimingOrigin{0,0,error}).status==WindowTimingStatus::InvalidInterval);
}

void explicit_window_conventions_and_delay() {
    auto stamp=content_window();stamp.latency_seconds={1,1000};
    const WindowTimingOrigin origin{0,0,0.};
    check_content_time(window_content_time(stamp,36000,{},origin),
        {-.001,.05588888888888889,.11277777777777778});
    const WindowTimingConvention samples{WindowCenter::FirstLastSamples,WindowEnd::LastSample,true};
    check_content_time(window_content_time(stamp,36000,samples,origin),{-.001,.055875,.11275});
    const WindowTimingConvention undelayed{WindowCenter::Interval,WindowEnd::Exclusive,false};
    stamp.frequency_dependent_latency=true;
    assert(window_content_time(stamp,36000,{},origin).status==WindowTimingStatus::FrequencyDependentLatency);
    check_content_time(window_content_time(stamp,36000,undelayed,origin),
        {0,.05688888888888889,.11377777777777778});
    stamp=content_window(18000);stamp.sample_count=1;
    check_content_time(window_content_time(stamp,36000,samples,origin),{.5,.5,.5});
}

void malformed_window_coordinates_are_unavailable() {
    const WindowTimingOrigin origin{0,0,0.};
    auto stamp=content_window();stamp.has_sample_interval=false;
    assert(window_content_time(stamp,36000,{},origin).status==WindowTimingStatus::MissingInterval);
    stamp=content_window();
    assert(window_content_time(stamp,0,{},origin).status==WindowTimingStatus::InvalidInterval);
    for(const auto begin:{INT64_C(-1),std::numeric_limits<std::int64_t>::max()})
        assert(window_content_time(content_window(begin),36000,{},origin).status==WindowTimingStatus::InvalidInterval);
    for(const auto count:{UINT64_C(0),std::numeric_limits<std::uint64_t>::max()}) {
        stamp=content_window();stamp.sample_count=count;
        assert(window_content_time(stamp,36000,{},origin).status==WindowTimingStatus::InvalidInterval);
    }
    stamp=content_window();stamp.latency_seconds.denominator=0;
    assert(window_content_time(stamp,36000,{},origin).status==WindowTimingStatus::InvalidInterval);
    const WindowTimingConvention invalid{static_cast<WindowCenter>(99),WindowEnd::Exclusive,true};
    assert(window_content_time(content_window(),36000,invalid,origin).status==WindowTimingStatus::InvalidInterval);
}
}
int main() {
    descriptor_and_scalar_contracts();
    mel_contracts();
    history_ring_contracts();
    unavailable_history_contracts();
    pool_reference_counting();
    retained_history_owns_source();
    malformed_history_never_reaches_retain();
    opaque_packet_contract();
    zero_history_rows_survive_retention();
    bounded_time_in_each_rounding_mode();
    real_window_center_and_confirmation_end();
    window_origin_is_removed_before_conversion();
    window_error_presence_is_not_a_known_zero();
    explicit_window_conventions_and_delay();
    malformed_window_coordinates_are_unavailable();
    std::cout<<"semantic contracts and bounded ownership passed\n";
}
