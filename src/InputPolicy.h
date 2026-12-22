#pragma once
#include <string_view>
namespace wb {
// Sim racing devices whose USB name may not say what they are. VNM's ids are
// from its firmware list; 0x0483 is the chip maker's, so never match it alone.
enum class SimDevice { None, Shifter, Handbrake, Pedals, Buttons };
struct SimDeviceId { unsigned vid, pid; SimDevice kind; };
constexpr SimDeviceId kSimDevices[] = {
    {0x0483, 0xA3D7, SimDevice::Shifter},     // VNM shifter
    {0x0483, 0xA3D8, SimDevice::Shifter},     // VNM sequential shifter
    {0x0483, 0xA3DE, SimDevice::Handbrake},   // VNM handbrake
    {0x0483, 0xA3DF, SimDevice::Pedals},      // VNM pedals v1
    {0x0483, 0xA4A8, SimDevice::Pedals},      // VNM pedals v2
    {0x0483, 0xA3DC, SimDevice::Buttons},     // VNM button box
    {0x0483, 0xA3D9, SimDevice::Buttons},     // VNM steering wheels
    {0x0483, 0xA3DA, SimDevice::Buttons},
    {0x0483, 0xA49D, SimDevice::Buttons},
    {0x3670, 0x0A04, SimDevice::Handbrake},   // Simagic TB-RS
    {0x0483, 0x0530, SimDevice::Handbrake},   // Simagic TB-1
};
inline SimDevice simDevice(unsigned vid, unsigned pid) {
    for (const SimDeviceId& d : kSimDevices) if (d.vid == vid && d.pid == pid) return d.kind;
    return SimDevice::None;
}
inline bool extraHardware(std::wstring_view lowerName, unsigned vid, unsigned pid) {
    const SimDevice kind = simDevice(vid, pid);
    if (kind != SimDevice::None) return kind != SimDevice::Pedals;
    return (vid == 0x478A && pid == 0x7353) ||
           (vid == 0x102A && pid == 0x1888) ||
           lowerName.find(L"oddor-gear") != std::wstring_view::npos;
}
inline bool padBaseline(int reads, bool live, bool menu) {
    return reads <= 6 || !live || menu;
}
}
