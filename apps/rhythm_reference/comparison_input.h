// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <offline/audio_decoder.h>
#include <QByteArray>
#include <QCryptographicHash>
#include <QString>
#include <QJsonObject>
#include <memory>
#include <span>

class ComparisonInput {
    std::unique_ptr<desktop_analysis::offline::AudioDecoder> decoder_;
    std::uint32_t rate_=48000;
    std::uint64_t intended_=0,limit_=0,position_=0;
    QByteArray hash_;
    QCryptographicHash synthetic_hash_{QCryptographicHash::Sha256};
public:
    ComparisonInput(const QString& wav,double synthetic_seconds,double maximum_seconds);
    std::size_t read(std::span<float>);
    std::uint32_t sample_rate() const noexcept {return rate_;}
    std::uint64_t length() const noexcept {return limit_;}
    std::uint64_t intended_length() const noexcept {return intended_;}
    QByteArray hash() const;
    bool synthetic() const noexcept {return !decoder_;}
};

// Separate controlled-clock reference; called only after analyzer execution.
// It uses the declared generator specification, never analyzer predictions.
QJsonObject comparison_synthetic_reference(const QString& track_id,double seconds,const QByteArray& input_sha256);
