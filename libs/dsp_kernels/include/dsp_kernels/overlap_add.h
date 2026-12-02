#pragma once
#include <cstddef>
#include <limits>
#include <span>
#include <vector>

namespace dsp_kernels {
enum class OverlapNormalization {WindowSquared,None};
enum class OverlapSampleSelection {All,Positive};

// Shared arithmetic for a prepared owner or an explicit caller-owned span.
// Each completed product is stored in the accumulator type before addition.
template<class T,class W>
void accumulate_overlap_sample(T& sum,T& weight,T weighted,W window,OverlapNormalization normalization) noexcept {
    sum+=weighted;
    if(normalization==OverlapNormalization::WindowSquared)weight+=static_cast<T>(window*window);
}
template<class T>
T normalized_overlap_sample(T sum,T weight,OverlapNormalization normalization) noexcept {
    return normalization==OverlapNormalization::WindowSquared && weight>std::numeric_limits<T>::min()?sum/weight:sum;
}
// sum and weights are disjoint input-frame-aligned accumulator slices.
// All three supporting spans cover at least frame.size() entries; the
// caller chooses and validates the destination offset before making slices.
template<class T,class W>
void accumulate_overlap_frame(std::span<T> sum,std::span<T> weights,std::span<const T> frame,
                              std::span<const W> window) noexcept {
    for(std::size_t i=0;i<frame.size();++i)
        accumulate_overlap_sample(sum[i],weights[i],static_cast<T>(frame[i]*window[i]),window[i],OverlapNormalization::WindowSquared);
}

// Explicit windowed overlap/add, optionally with sum-of-squared-window
// compensation (ISTFT default) or raw summation. Optional positive selection
// is applied after window multiplication, before summation.
class PreparedOverlapAdd {
public:
    static bool storage_bytes(std::size_t frames,std::size_t window_length,std::size_t hop,
        OverlapNormalization,OverlapSampleSelection,std::size_t&) noexcept;
    std::size_t workspace_bytes() const noexcept {return (window_.capacity()+sum_.capacity()+weight_.capacity())*sizeof(float);}
    bool prepare(std::size_t maximum_frames,std::span<const float> window,
                 std::size_t hop=1,bool center=true,
                 OverlapNormalization=OverlapNormalization::WindowSquared,
                 OverlapSampleSelection=OverlapSampleSelection::All);
    void reset() noexcept;
    // WindowSquared + All accepts exactly the ordered interval [0, frames).
    // Only a completed sequence with the same geometry may reuse its weights.
    // The ordered caller keeps its round-to-nearest environment during a run.
    bool reset_ordered(std::size_t frames) noexcept;
    bool add(std::size_t frame,std::span<const float> values) noexcept;
    bool finish(std::span<float> output) const noexcept;
private:
    void configure(std::size_t,std::span<const float>,std::size_t,bool,OverlapNormalization,OverlapSampleSelection);
    std::size_t maximum_frames_=0,hop_=1,offset_=0,used_=0;
    void reset_signal() noexcept;
    bool accumulate(std::size_t,float,float) noexcept;
    bool add_samples(std::size_t,std::span<const float>) noexcept;
    bool add_with_cached_weights(std::size_t,std::span<const float>) noexcept;
    std::size_t cached_weight_frames_=0,ordered_frames_=0,next_ordered_frame_=0;
    bool cacheable_weights_=false,reuse_weights_=false,ordered_=false;
    OverlapNormalization normalization_=OverlapNormalization::WindowSquared;
    OverlapSampleSelection selection_=OverlapSampleSelection::All;
    bool valid_=false;
    std::vector<float> window_,sum_,weight_;
};
}
