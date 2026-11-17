// SPDX-License-Identifier: MIT
#include <mir_native_runtime/value.h>
#include <limits>
#include <array>
#include <span>
#include <algorithm>
#include <type_traits>
namespace mir_native_runtime {
namespace {
bool add(std::size_t& count,std::size_t value) noexcept {
    if(value>std::numeric_limits<std::size_t>::max()-count)return false;
    count+=value;return true;
}
bool dense_size(std::span<const std::size_t> shape,std::size_t& count) noexcept {
    if(std::any_of(shape.begin(),shape.end(),[](auto n){return n>std::size_t(PTRDIFF_MAX);}))return false;
    count=1;if(std::find(shape.begin(),shape.end(),0)!=shape.end()){count=0;return true;}
    for(auto n:shape){if(n>std::numeric_limits<std::size_t>::max()/count)return false;count*=n;}
    return true;
}
bool bool_data(std::span<const std::uint8_t> values) noexcept {return std::all_of(values.begin(),values.end(),[](auto x){return x<=1;});}
template<class T> constexpr bool matrix=std::is_same_v<T,Float32Matrix> || std::is_same_v<T,Float64Matrix> || std::is_same_v<T,Int32Matrix> || std::is_same_v<T,Int64Matrix>;
template<class T> bool count_tensor(const DenseTensor<T>& value,std::size_t& count) noexcept {
    if(!dense_size(value.shape,count) || count!=value.data.size())return false;
    if constexpr(std::is_same_v<T,std::uint8_t>)if(!bool_data(value.data))return false;
    return add(count,value.shape.size());
}
bool count_events(const EventGroups& groups,std::size_t& count) noexcept {
    count=groups.size();
    for(const auto& [group,features]:groups){
        (void)group;
        if(!add(count,features.size()))return false;
        for(const auto& feature:features)
            if(!add(count,6) || !add(count,feature.values.size()) || !add(count,feature.label.size()))return false;
    }
    return true;
}
template<class T> bool count_sequence(const T& value,std::size_t& count) noexcept {
    if constexpr(matrix<T> || std::is_same_v<T,Utf8Vector>){
        count=value.size();
        for(const auto& row:value)if(!add(count,row.size()))return false;
        return true;
    }else if constexpr(requires{value.size();}){count=value.size();return true;}
    else {count=1;return true;}
}
template<class T> bool count_values(const T& value,std::size_t& count) noexcept {
    if constexpr(std::is_same_v<T,EventGroups>)return count_events(value,count);
    else if constexpr(requires{value.shape;value.data;})return count_tensor(value,count);
    else if constexpr(std::is_same_v<T,None>){count=0;return true;}
    else if constexpr(std::is_same_v<T,BoolVector>){count=value.data.size();return bool_data(value.data);}
    else return count_sequence(value,count);
}
template<class T> std::vector<std::size_t> shape_values(const T& value) {
    if constexpr(std::is_same_v<T,EventGroups>)return {};
    else if constexpr(requires{value.shape;value.data;})return value.shape;
    else if constexpr(std::is_same_v<T,BoolVector>)return {value.data.size()};
    else if constexpr(matrix<T>){
        const auto width=value.empty()?0:value.front().size();
        const bool regular=std::all_of(value.begin(),value.end(),[&](const auto& row){return row.size()==width;});
        return regular?std::vector<std::size_t>{value.size(),width}:std::vector<std::size_t>{value.size()};
    }else if constexpr(requires{value.size();} && !std::is_same_v<T,std::string>)return {value.size()};
    else return {};
}
}
ValueType value_type(const Value& value) noexcept {return static_cast<ValueType>(value.index());}
std::string_view value_type_name(ValueType type) noexcept {
    static constexpr std::array<std::string_view,29> names{"float32","float64","int32","bool","utf8","float32_vector","float64_vector","int32_vector","utf8_vector","float32_ragged","complex32_vector","uint32","uint32_vector",
        "none","float64_ragged","int64_vector","int64_ragged","float32_tensor","float64_tensor","complex32_tensor","complex64_tensor","bool_vector","bool_tensor","int64_tensor","int64","complex64_vector","int32_tensor","int32_ragged","event_groups"};
    const auto index=static_cast<std::size_t>(type);return index<names.size()?names[index]:std::string_view{};
}
bool value_elements(const Value& value,std::size_t& count) noexcept {
    if(value.valueless_by_exception())return false;
    std::size_t result=0;
    if(!std::visit([&](const auto& item){return count_values(item,result);},value))return false;
    count=result;return true;
}
bool value_shape(const Value& value,std::vector<std::size_t>& output) {
    std::size_t count=0;if(!value_elements(value,count))return false;
    output=std::visit([](const auto& item){return shape_values(item);},value);return true;
}
}
