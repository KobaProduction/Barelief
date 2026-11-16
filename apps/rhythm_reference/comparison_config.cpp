// SPDX-License-Identifier: AGPL-3.0-or-later
#include "comparison_config.h"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QStringList>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <type_traits>

namespace {
using Config=librosa_rhythm::Config;
void require(bool value,const char* message) {if(!value)throw std::invalid_argument(message);}
template<class T> struct Field {const char* key;T Config::*member;};
constexpr std::array<Field<double>,2> doubles{{{"history_seconds",&Config::history_seconds},{"tempogram_seconds",&Config::tempogram_seconds}}};
constexpr std::array<Field<std::uint32_t>,6> integers{{{"mel_bands",&Config::mel_bands},{"lag",&Config::lag},
    {"frequency_maximum",&Config::frequency_maximum},{"onset_aggregation",&Config::onset_aggregation},
    {"selected_group",&Config::selected_group},{"tempo_aggregation",&Config::tempo_aggregation}}};
constexpr std::array<Field<float>,4> floats{{{"start_bpm",&Config::start_bpm},{"tempo_spread",&Config::tempo_spread},
    {"maximum_bpm",&Config::maximum_bpm},{"tightness",&Config::tightness}}};
constexpr std::array<Field<bool>,3> flags{{{"onset_center",&Config::onset_center},{"detrend",&Config::detrend},{"trim",&Config::trim}}};
template<class T> T scalar(const QJsonValue& value) {
    if constexpr(std::is_same_v<T,bool>){require(value.isBool(),"Configuration boolean has wrong type");return value.toBool();}
    else {
        require(value.isDouble(),"Configuration number has wrong type");const auto n=value.toDouble();
        require(std::isfinite(n) && n>=double(std::numeric_limits<T>::lowest()) && n<=double(std::numeric_limits<T>::max()),"Configuration number is outside its type range");
        if constexpr(std::is_integral_v<T>)require(n==std::floor(n),"Configuration integer is fractional");
        return T(n);
    }
}
template<class T,std::size_t count> void read_fields(const QJsonObject& object,Config& config,const std::array<Field<T>,count>& fields) {
    for(const auto& field:fields){const auto key=QLatin1String(field.key);if(object.contains(key))config.*field.member=scalar<T>(object.value(key));}
}
template<class T,std::size_t count> void write_fields(QJsonObject& object,const Config& config,const std::array<Field<T>,count>& fields) {
    for(const auto& field:fields){
        if constexpr(std::is_same_v<T,bool>)object.insert(QLatin1String(field.key),config.*field.member);
        else object.insert(QLatin1String(field.key),double(config.*field.member));
    }
}
template<class T,std::size_t count> void names(QStringList& result,const std::array<Field<T>,count>& fields) {
    for(const auto& field:fields)result.append(QLatin1String(field.key));
}
void known(const QJsonObject& object,const QStringList& allowed) {
    for(auto i=object.constBegin();i!=object.constEnd();++i)
        if(!allowed.contains(i.key()))throw std::invalid_argument(("Unknown or unsupported comparison configuration key: "+i.key()).toStdString());
}
QJsonObject object(const QJsonValue& value) {require(value.isObject(),"Configuration field must be an object");return value.toObject();}
QJsonArray array(const QJsonValue& value) {require(value.isArray(),"Configuration field must be an array");return value.toArray();}
void groups(const QJsonArray& values,Config& config) {
    config.groups.clear();config.groups.reserve(std::size_t(values.size()));
    for(const auto value:values){std::vector<std::uint32_t> group;
        const auto indices=array(value);
        for(const auto index:indices)group.push_back(scalar<std::uint32_t>(index));
        config.groups.push_back(std::move(group));}
}
void ratios(const QJsonArray& values,Config& config) {
    config.ratio_factors.values.clear();config.ratio_factors.values.reserve(std::size_t(values.size()));
    for(const auto value:values)config.ratio_factors.values.push_back(scalar<float>(value));
}
domain::ProcessingParameterValue peak_value(const QString& key,const QJsonValue& value) {
    if(key=="normalize")return scalar<bool>(value);
    if(key=="delta"){const auto n=scalar<float>(value);require(n>=0,"Peak delta must be nonnegative");return signal_contracts::NumericLiteral{n};}
    const auto n=scalar<std::uint32_t>(value);
    if(key=="post_max" || key=="post_average")require(n>0,"Peak post windows must be positive");
    if(key=="selection")require(n<=2,"Peak selection must be 0, 1 or 2");
    return signal_contracts::NumericLiteral{std::uint64_t(n)};
}
void peaks(const QJsonObject& values,Config& config) {
    known(values,{"pre_max","post_max","pre_average","post_average","wait","delta","normalize","selection"});
    config.peak_settings.values.clear();
    for(auto i=values.constBegin();i!=values.constEnd();++i)config.peak_settings.values.push_back({i.key().toStdString(),peak_value(i.key(),i.value())});
}
librosa_rhythm::AcfEvidence evidence(const QJsonValue& value) {
    require(value.isString(),"ACF evidence must be a string");
    if(value=="auto")return librosa_rhythm::AcfEvidence::Auto;
    if(value=="real")return librosa_rhythm::AcfEvidence::Real;
    if(value=="complex_magnitude")return librosa_rhythm::AcfEvidence::ComplexMagnitude;
    throw std::invalid_argument("ACF evidence must be auto, real or complex_magnitude");
}
QString evidence_name(librosa_rhythm::AcfEvidence value) {
    if(value==librosa_rhythm::AcfEvidence::Auto)return "auto";
    return value==librosa_rhythm::AcfEvidence::Real?"real":"complex_magnitude";
}
void known_librosa(const QJsonObject& values) {
    QStringList allowed{"groups","ratio_factors","peak_settings","acf_evidence"};
    names(allowed,doubles);names(allowed,integers);names(allowed,floats);names(allowed,flags);known(values,allowed);
}
void read_librosa(const QJsonObject& values,Config& config) {
    known_librosa(values);
    read_fields(values,config,doubles);read_fields(values,config,integers);read_fields(values,config,floats);read_fields(values,config,flags);
    if(values.contains("groups"))groups(array(values.value("groups")),config);
    if(values.contains("ratio_factors"))ratios(array(values.value("ratio_factors")),config);
    if(values.contains("peak_settings"))peaks(object(values.value("peak_settings")),config);
    if(values.contains("acf_evidence"))config.acf_evidence=evidence(values.value("acf_evidence"));
}
QJsonObject read_file(const QString& path) {
    QFile file(path);require(file.open(QIODevice::ReadOnly),"Cannot open comparison configuration");
    constexpr qsizetype maximum=1048576;const auto bytes=file.read(maximum+1);
    require(bytes.size()<=maximum && file.atEnd(),"Comparison configuration exceeds 1 MiB");
    QJsonParseError error;const auto document=QJsonDocument::fromJson(bytes,&error);
    require(error.error==QJsonParseError::NoError && document.isObject(),"Malformed comparison configuration JSON");return document.object();
}
QJsonObject peak_json(const Config& config) {
    QJsonObject result;
    for(const auto& parameter:config.peak_settings.values){
        if(const auto* flag=std::get_if<bool>(&parameter.value))result.insert(QString::fromStdString(parameter.key),*flag);
        else if(const auto* number=std::get_if<signal_contracts::NumericLiteral>(&parameter.value))
            result.insert(QString::fromStdString(parameter.key),std::visit([](auto n){return double(n);},*number));
        else throw std::invalid_argument("Unsupported peak parameter value in comparison export");
    }
    return result;
}
QJsonArray group_json(const Config& config) {
    QJsonArray result;
    for(const auto& group:config.groups){QJsonArray indices;for(const auto index:group)indices.append(int(index));result.append(indices);}
    return result;
}
QJsonArray ratio_json(const Config& config) {
    QJsonArray result;for(const auto factor:config.ratio_factors.values)result.append(double(factor));return result;
}
}
void apply_comparison_config(const QString& path,full_comparison::Config& config) {
    const auto document=read_file(path);known(document,{"schema","librosa"});
    require(document.value("schema")=="rhythm-comparison-config.v1","Expected rhythm-comparison-config.v1");
    auto candidate=config;read_librosa(object(document.value("librosa")),candidate.librosa);
    require(librosa_rhythm::valid_config(candidate.librosa,candidate.frontend),"Invalid Librosa configuration for selected physical frontend");
    config=std::move(candidate);
}
QJsonObject comparison_librosa_configuration(const Config& config) {
    QJsonObject result;write_fields(result,config,doubles);write_fields(result,config,integers);write_fields(result,config,floats);write_fields(result,config,flags);
    result.insert("groups",group_json(config));result.insert("ratio_factors",ratio_json(config));result.insert("peak_settings",peak_json(config));
    result.insert("acf_evidence",evidence_name(config.acf_evidence));
    result.insert("selected_acf_evidence",evidence_name(librosa_rhythm::selected_acf_evidence(config)));
    result.insert("external_log_prior",config.log_prior.node>=0?QJsonValue("graph_project_only"):QJsonValue::Null);return result;
}
