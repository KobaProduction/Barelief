// SPDX-License-Identifier: AGPL-3.0-or-later
#include "comparison_input.h"
#include "wave_input.h"
#include <QFile>
#include <QJsonArray>
#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace {
void require(bool success,const char* message) {if(!success)throw std::invalid_argument(message);}
QByteArray file_hash(const QString& path) {
    QFile file(path);require(file.open(QIODevice::ReadOnly),"Cannot hash comparison WAV");
    QCryptographicHash hash(QCryptographicHash::Sha256);require(hash.addData(&file),"Cannot read comparison WAV hash");
    return hash.result().toHex();
}
float changing_tones(std::uint64_t sample,std::uint32_t rate) noexcept {
    const auto time=double(sample)/rate;
    if(time>=6 && time<7)return 0;
    const auto clock=time<8?2.*time:16.+1.5*(time-8.);
    const auto phase=std::fmod(clock+(time>=10?.25:0.),1.);
    const auto attack=std::exp(-phase*30.);double value=0;
    for(unsigned tone=0;tone<8;++tone){
        const auto hz=110.*std::pow(2.,double(tone)/3.)+double(tone+1)*4.*std::sin(time*.7);
        value+=std::sin(2.*std::numbers::pi*hz*time+double(tone)*.3)/(8.*double(tone+1));
    }
    return float(value*(.08+.75*attack));
}
void reference_attacks(QJsonArray& beats,QJsonArray& onsets,std::uint64_t first,std::uint64_t step,std::uint64_t stop) {
    for(auto sample=first;sample<stop;sample+=step){
        const auto time=double(sample)/48000;beats.append(time);
        if(sample<288000 || sample>=336000)onsets.append(time);
    }
}
QJsonArray reference_tempo(double seconds) {
    QJsonArray result{QJsonObject{{"start_s",0.},{"end_s",std::min(seconds,8.)},{"bpm",120.}}};
    if(seconds>8)result.append(QJsonObject{{"start_s",8.},{"end_s",seconds},{"bpm",90.}});
    return result;
}
}
ComparisonInput::ComparisonInput(const QString& wav,double synthetic_seconds,double maximum_seconds) {
    if(wav.isEmpty()){
        require(std::isfinite(synthetic_seconds) && synthetic_seconds>0 && synthetic_seconds<=120,"Synthetic duration must be 0..120 seconds");
        intended_=limit_=std::uint64_t(std::ceil(synthetic_seconds*rate_));return;
    }
    const auto info=inspect_wave_input(wav);decoder_=std::make_unique<desktop_analysis::offline::AudioDecoder>();QString error;
    require(decoder_->open(wav,error,application::frequency_analysis::ChannelPolicy::Mean),"Cannot decode comparison WAV");
    rate_=decoder_->sample_rate();intended_=decoder_->length();limit_=intended_;
    require(rate_==info.sample_rate && intended_==info.frames && rate_ && intended_,"Comparison WAV metadata mismatch");
    if(maximum_seconds>0)limit_=std::min(limit_,std::uint64_t(std::ceil(maximum_seconds*rate_)));
    hash_=file_hash(wav);
}
std::size_t ComparisonInput::read(std::span<float> packet) {
    const auto count=std::size_t(std::min(std::uint64_t(packet.size()),limit_-position_));
    if(!count)return 0;
    if(decoder_){
        QString error;std::size_t decoded=0;
        require(decoder_->read(packet.first(count),decoded,error) && decoded==count,"Comparison WAV decoding failed or ended early");
    }else {
        for(std::size_t i=0;i<count;++i)packet[i]=changing_tones(position_+i,rate_);
        static_assert(std::endian::native==std::endian::little);
        synthetic_hash_.addData(QByteArrayView(reinterpret_cast<const char*>(packet.data()),qsizetype(count*sizeof(float))));
    }
    require(std::all_of(packet.begin(),packet.begin()+std::ptrdiff_t(count),[](float value){return std::isfinite(value);}),"Nonfinite comparison PCM");
    position_+=count;return count;
}
QByteArray ComparisonInput::hash() const {return decoder_?hash_:synthetic_hash_.result().toHex();}
QJsonObject comparison_synthetic_reference(const QString& track_id,double seconds,const QByteArray& input_sha256) {
    require(std::isfinite(seconds) && seconds>0 && seconds<=120,"Invalid controlled synthetic reference duration");
    const auto limit=std::uint64_t(std::llround(seconds*48000));QJsonArray beats,onsets;
    reference_attacks(beats,onsets,0,24000,std::min(limit,std::uint64_t{384000}));
    reference_attacks(beats,onsets,384000,32000,std::min(limit,std::uint64_t{480000}));
    reference_attacks(beats,onsets,504000,32000,limit);
    return {{"schema","rhythm-groundtruth.v1"},{"track_id",track_id},
        {"provenance",QJsonObject{{"semantics","synthetic declared gain-attack clock, tempo change and quarter-cycle phase advance; not perceptual annotations"},
            {"audio_sha256",QString::fromLatin1(input_sha256)},{"dataset_split","synthetic"},{"use","regression"},
            {"reference_semantics",QJsonObject{{"onsets","synthetic_gain_attack.v1"},{"beats","synthetic_clock_grid.v1"},{"tempo_unit","quarter_notes_per_minute"}}},
            {"generator",QJsonObject{{"sample_rate_hz",48000},{"changing_tones",8},{"silent_interval_s",QJsonArray{6.,7.}},
                {"tempo_change_s",8.},{"phase_change_s",10.},{"phase_advance_cycles",.25},{"beats_continue_through_muted_interval",true}}}}},
        {"epochs",QJsonArray{QJsonObject{{"epoch",1},{"start_s",0.},{"end_s",seconds},{"onsets_s",onsets},{"beats_s",beats},
            {"onsets_extent_s",QJsonArray{0.,seconds}},{"beats_extent_s",QJsonArray{0.,seconds}},{"tempo",reference_tempo(seconds)}}}}};
}
