#pragma once
#include <core_app/numeric_graph_builder.h>
#include <core_app/numeric_default_graph.h>
#include <domain/music/contracts.h>
#include <string>

namespace rhythm_frontend {
// Explicit graph endpoints. No consumer needs to search ancestry or read Fs/N
// from another frame's metadata to configure its numerical operation.
struct Port { domain::NodeId node=-1; domain::PortId port=0; };
struct Profile {
    std::uint32_t sample_rate=domain::streaming_rhythm_profile::analysis_rate_hz;
    std::uint32_t fft_size=domain::streaming_rhythm_profile::fft_size;
    std::uint32_t hop_samples=domain::streaming_rhythm_profile::hop_samples;
    std::string window_function{domain::streaming_rhythm_profile::window_function};
    bool periodic=domain::streaming_rhythm_profile::periodic_window;
    double grid_refresh_seconds=.2;
};
struct Ports {
    Port pcm,unwindowed_pcm,windowed_pcm,coefficients;
    Port sample_rate,fft_size,hop_samples,frame_rate,bin_hz;
    // Full positive half k=0..N/2, including real DC/Nyquist and zero
    // imaginary endpoints. Raw spectra are unnormalised, without Billboard.
    Port real,imaginary,dc,magnitude,power,phase;
    // Explicit shared selection k=1..N/2: DC excluded, Nyquist retained.
    Port useful_real,useful_imaginary,useful_magnitude,useful_power,useful_phase;
    // FFT/window compensated peak amplitude, still without Billboard.
    Port calibrated_amplitude,useful_calibrated_amplitude;
};
struct ObserverPorts {Port amplitude,features,history;};
// Pure cold configuration queries. Returns zero for invalid configuration.
std::uint32_t frames_for_seconds(double seconds,const Profile&) noexcept;
std::uint32_t grid_refresh_frames(const Profile&) noexcept;
// Read-only cold admission of the referenced shared frontend's physical
// geometry/window. Cadence and unrelated graph nodes are independent.
bool matches_profile(const examples::Builder&,const Ports&,const Profile&) noexcept;

bool valid_profile(const Profile&) noexcept;
Ports endpoints(domain::NodeId first_id=10000) noexcept;
// Appends only the shared frontend to an existing mono-PCM graph. Source PCM
// and its Fs control are explicit inputs; the source contract is validated.
// IDs [first_id,first_id+31] are reserved. Uses the existing graph executor.
Ports append(examples::Builder&,Port pcm,Port source_sample_rate,const Profile& = {},domain::NodeId first_id=10000);
// The unquantized MIDI 48–95 lane on the caller's calibrated amplitude port.
Port append_note_spectrum(examples::Builder&,const Ports&,const Profile&,Port amplitude,domain::NodeId id);
// The compact 512x96 UInt8 observer is independent of family history lengths.
// Billboard is applied here only; its fixed fitted curve requires 36k/4096.
ObserverPorts append_compact_observer(examples::Builder&,const Ports&,const Profile& = {},
    bool billboard=true,domain::NodeId first_id=11000);
// Standalone preparation/inspection fixture with one external mono source id1.
// Feed that source through PreparedGraph; source rate/packet bound are explicit.
examples::Builder make(const Profile& = {},std::uint32_t source_rate=48000,std::uint32_t packet_samples=4096);
NumericExampleGraph example(const Profile& = {});
}
