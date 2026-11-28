// vst3scan.exe <bundle.vst3>: loads one VST3 module in its own process (so a crashing or hanging plugin can't take
// PluginRack down) and prints its effect classes as JSON after a marker line. Plugins may print to stdout too.
#include "common.h"
#include "vst3host.h"

#include <objbase.h>

int wmain(int argc, wchar_t **argv) {
    if (argc < 2) return 2;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    char err[512] = {0};
    char *json = vst3_scan_module(narrow(argv[1]).c_str(), err, sizeof err);
    std::string msg = json ? std::string("\n@@PRJSON@@\n") + json + "\n" : std::string("\n@@PRERR@@\n") + err + "\n";
    DWORD wrote = 0;
    WriteFile(out, msg.data(), (DWORD)msg.size(), &wrote, nullptr);
    FlushFileBuffers(out);
    // Skip plugin teardown: some modules crash in their DLL detach code.
    TerminateProcess(GetCurrentProcess(), json ? 0 : 1);
    return 0;
}
