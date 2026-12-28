#pragma once

#include <string>

namespace plx_disp {

// One local Xauthority file per desktop. The display number is chosen later
// by Labwc, and Xwayland may only start when the first client connects.
class XwaylandAuth {
public:
    XwaylandAuth() = default;
    XwaylandAuth(const XwaylandAuth&) = delete;
    XwaylandAuth& operator=(const XwaylandAuth&) = delete;
    ~XwaylandAuth();

    bool start(const std::string& root);
    void set_guest_environment() const;

private:
    std::string host_dir_;
    std::string guest_dir_;
};

}  // namespace plx_disp
