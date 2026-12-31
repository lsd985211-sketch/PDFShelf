#pragma once
#include <string>
#include <windows.h>
#include <filesystem>

std::string instance_tag(const std::filesystem::path &profile, const std::string &key);
HWND find_instance_window(const std::string &tag, bool reader, DWORD *pidOut = nullptr);
bool activate_instance(const std::string &tag, bool reader);

enum class InstanceResult { Owned, Activated, Busy };
class InstanceGate {
public:
    std::string tag;
    InstanceResult result = InstanceResult::Owned;
    explicit InstanceGate(const std::filesystem::path &profile, const std::string &key, bool reader = false);
    ~InstanceGate();
    InstanceGate(const InstanceGate &) = delete;
    InstanceGate &operator=(const InstanceGate &) = delete;
private:
    HANDLE gate = nullptr;
    bool held = false;
};
