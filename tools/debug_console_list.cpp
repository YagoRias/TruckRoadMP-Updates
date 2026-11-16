// Debug helper: prints what find_console_list sees inside the dispatcher.
#include <cstdio>
#include <cstring>
#include <string>

#include "cheat_bridge.hpp"
#include "console_registry.hpp"

using namespace TruckRoad::cheat;

int main(int argc, char** argv) {
    const char* path = argc > 1 ? argv[1]
        : "D:\\Steam\\steamapps\\common\\Euro Truck Simulator 2\\bin\\win_x64\\eurotrucks2.exe";
    PeFileReader reader;
    if (!reader.open(path)) { printf("open failed\n"); return 1; }

    uint64_t dispatcher = 0;
    std::string error;
    printf("find_dispatcher: %d\n", (int)find_dispatcher(reader, dispatcher, error));
    printf("dispatcher = 0x%llX\n", (unsigned long long)dispatcher);
    if (!dispatcher) { printf("error: %s\n", error.c_str()); return 1; }

    const uint8_t* code = reader.at(dispatcher);
    printf("code ptr = %p\n", (const void*)code);
    for (int i = 0; i < 8; ++i) printf("%02X ", code[0x195 + i]);
    printf("\n");

    for (const PeRegion& r : reader.regions()) {
        printf("region %-8s va=0x%llX size=0x%llX raw=0x%llX raw_size=0x%llX w=%d x=%d\n",
               "", (unsigned long long)r.va, (unsigned long long)r.size,
               (unsigned long long)r.raw, (unsigned long long)r.raw_size,
               (int)r.writable, (int)r.executable);
    }

    ConsoleList list;
    printf("find_console_list: %d\n", (int)find_console_list(reader, dispatcher, list, error));
    printf("head=0x%llX sentinel=0x%llX error=%s\n",
           (unsigned long long)list.head_va, (unsigned long long)list.sentinel_va, error.c_str());
    return 0;
}
