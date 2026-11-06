#pragma once

#include <string>
#include <vector>
#include <cstdint>

namespace TruckRoad {

struct JobContract {
    std::string source_city;
    std::string source_company;
    std::string destination_city;
    std::string destination_company;
    std::string cargo_name;
    std::string cargo_id;
    double weight_tons = 15.0;
    int urgency = 1; // 0=Standard, 1=Urgent, 2=Critical
    std::string trailer_model = "trailer.curtain_45";
    bool teleport_loading_bay = false;
};

#pragma pack(push, 1)
struct SharedMemoryJobData {
    uint32_t magic; // 0x54524A42 ("TRJB" - TruckRoad Job)
    uint32_t version;
    char source_city[48];
    char source_company[48];
    char dest_city[48];
    char dest_company[48];
    char cargo_name[48];
    char cargo_id[32];
    double weight_tons;
    uint32_t urgency;
    char trailer_model[48];
    uint32_t active;
};
#pragma pack(pop)

class SiiInjector {
public:
    static SiiInjector& get() {
        static SiiInjector instance;
        return instance;
    }

    // Inject job contract into active savegame / SII files and shared memory buffer
    bool inject_job(const JobContract& job, std::string& out_msg);

    // Retrieve active contract (if any)
    bool get_active_job(JobContract& out_job);

    // Cancel / clear active contract
    void clear_job();

private:
    SiiInjector() = default;
    ~SiiInjector() = default;

    bool write_shared_memory(const JobContract& job);
    bool write_sii_save_manifest(const JobContract& job, const std::string& ets2_docs_dir);
    bool inject_into_game_sii(const std::string& file_path, const JobContract& job);

    JobContract m_active_job{};
    bool m_has_active_job = false;
};

} // namespace TruckRoad
