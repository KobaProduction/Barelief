#pragma once
#include <memory>
#include <cstdint>
#include <optional>
#include <string_view>

namespace pipeline {
struct SessionEdge {
    std::int32_t from=-1,to=-1;
    std::uint16_t output_port=0,input_port=0;
    std::uint8_t conversion=0;
};
class SessionGraph {
public:
    explicit operator bool() const noexcept {return bool(owner_);}
    std::string_view id() const noexcept {return owner_?id_:std::string_view{};}
    std::optional<SessionEdge> edge(std::size_t index) const noexcept {
        return owner_?edge_(owner_.get(),index):std::nullopt;
    }
    friend bool operator==(const SessionGraph& left,const SessionGraph& right) noexcept {return left.owner_==right.owner_;}
private:
    std::shared_ptr<const void> owner_;
    std::string_view id_;
    std::optional<SessionEdge> (*edge_)(const void*,std::size_t) noexcept=nullptr;
    friend struct CoreGraphAccess;
};
class SessionNodeView {
public:
    explicit operator bool() const noexcept {return node_!=nullptr;}
private:
    const void* node_=nullptr;
    friend struct CoreGraphAccess;
};
struct SessionAdmissionLimits {
    std::size_t max_nodes=0,max_edges=0,max_ports_per_node=0,max_parameters_per_node=0;
    std::size_t max_text_bytes=0,max_owned_metadata_bytes=0;
    struct FrameBudget {
        std::size_t max_planes=0,max_elements=0,max_payload_bytes=0,max_metadata_bytes=0;
        std::size_t max_string_bytes=0,max_coordinate_bytes=0;
    } frame;
};
}
