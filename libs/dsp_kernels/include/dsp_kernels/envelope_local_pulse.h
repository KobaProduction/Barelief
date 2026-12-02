// SPDX-License-Identifier: ISC
#pragma once
#include <dsp_kernels/local_pulse.h>
#include <dsp_kernels/tempogram_sequence.h>
namespace dsp_kernels {
struct EnvelopeLocalPulseConfig {
    float sample_rate=44100;
    std::size_t hop_samples=512;
    LocalPulseConfig pulse;
    bool reuse_complete_windows=false;
};
struct LocalPulseChannelInput {
    std::span<const float> envelope,log_prior;
    FloatMatrixSource log_prior_rows;
};
// Envelope -> complex Fourier tempogram -> source phase selection -> shared
// inverse/overlap-add -> positive/max normalization. No magnitude-only proxy.
class PreparedEnvelopeLocalPulse {
public:
    static bool storage_bytes(std::size_t,EnvelopeLocalPulseConfig,std::span<const float>,std::size_t&) noexcept;
    std::size_t workspace_bytes() const noexcept {
        return fourier_.workspace_bytes()+pulse_.workspace_bytes()+
            (batch_pulse_.capacity()+previous_envelope_.capacity()+cached_frames_.capacity())*sizeof(float);
    }
    bool prepare(std::size_t maximum_frames,EnvelopeLocalPulseConfig={},std::span<const float> coefficients={});
    bool process(std::span<const float>,std::span<float> pulse,std::span<const float> log_prior={},
        FloatMatrixSource log_prior_rows={}) noexcept;
    bool process_channels(std::span<const std::span<const float>>,FloatMatrixBatchDestination,
        std::span<const float> log_prior={}) noexcept;
    bool process_channels(std::span<const LocalPulseChannelInput>,FloatMatrixBatchDestination) noexcept;
    void reset_reuse() noexcept {previous_cached_frames_=last_reused_frames_=0;}
    std::size_t last_reused_frames() const noexcept {return last_reused_frames_;}
    std::span<const float> coordinates_bpm() const noexcept {return fourier_.coordinates_bpm();}
    std::size_t tempogram_frames(std::size_t count) const noexcept {return fourier_.frames(count);}
private:
    bool prepare_processors(std::size_t,EnvelopeLocalPulseConfig,std::span<const float>);
    bool process_channel(std::span<const float>,std::size_t,FloatMatrixBatchDestination,
        std::span<const float>,FloatMatrixSource) noexcept;
    struct Rows {PreparedTempogramSequence* processor;std::span<const float> envelope;};
    static bool read(const void*,std::size_t,std::span<float>) noexcept;
    void prepare_reuse(std::size_t,std::size_t);
    struct FrameRange {
        std::size_t first=0,end=0;
        std::size_t size() const noexcept {return end>first?end-first:0;}
    };
    struct FrameMatch {FrameRange frames;std::size_t shift=0;};
    static FrameRange matched_frames(std::span<const float>,std::span<const float>,
                                     const TemporalWindowConfig&,FrameRange) noexcept;
    FrameRange reusable_at(std::span<const float>,const TemporalWindowConfig&,FrameRange,std::size_t shift) const noexcept;
    FrameMatch best_match(std::span<const float>,const TemporalWindowConfig&,FrameRange) const noexcept;
    FrameRange reuse_frames(std::span<const float>,const TemporalWindowConfig&,FrameRange) noexcept;
    bool process_reusing(const Rows&,std::span<float>,std::size_t frames) noexcept;
    PreparedTempogramSequence fourier_;
    PreparedLocalPulse pulse_;
    std::vector<float> batch_pulse_;
    std::vector<float> previous_envelope_,cached_frames_;
    std::size_t previous_samples_=0,previous_first_frame_=0,previous_cached_frames_=0,last_reused_frames_=0;
    std::size_t maximum_frames_=0;
};
}
