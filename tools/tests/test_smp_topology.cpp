#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <vector>

#include "Boot/Limine/QKBootLimineRequests.h"

int main()
{
    using namespace QK::Boot::Limine;
    limine_mp_info ap0{};
    limine_mp_info bsp{};
    limine_mp_info ap1{};
    ap0.processor_id = 0;
    ap0.lapic_id = 81;
    bsp.processor_id = 47;
    bsp.lapic_id = 24;
    ap1.processor_id = 7000;
    ap1.lapic_id = 43;
    limine_mp_info* cpus[] = {&ap0, nullptr, &bsp, &ap1};
    limine_mp_response response{};
    response.bsp_lapic_id = bsp.lapic_id;
    response.cpu_count = 4;
    response.cpus = cpus;
    FApAssignment assignments[3]{};
    QC::usize count = 99;

    assert(BuildApAssignments(&response, assignments, 2, count) == EMpTopologyError::None);
    assert(count == 2);
    assert(assignments[0].cpu == &ap0 && assignments[0].cpuIndex == 1);
    assert(assignments[1].cpu == &ap1 && assignments[1].cpuIndex == 2);
    assert(BuildApAssignments(&response, assignments, 1, count) == EMpTopologyError::TooManyAps);
    assert(count == 0);

    ap1.lapic_id = ap0.lapic_id;
    assert(BuildApAssignments(&response, assignments, 2, count) ==
           EMpTopologyError::DuplicateLapicId);
    assert(count == 0);
    ap1.lapic_id = 43;
    response.bsp_lapic_id = 999;
    assert(BuildApAssignments(&response, assignments, 3, count) == EMpTopologyError::MissingBsp);
    assert(count == 0);
    assert(BuildApAssignments(nullptr, assignments, 2, count) ==
           EMpTopologyError::InvalidResponse);

    limine_mp_info* bspOnly[] = {&bsp};
    response.bsp_lapic_id = bsp.lapic_id;
    response.cpu_count = 1;
    response.cpus = bspOnly;
    assert(BuildApAssignments(&response, nullptr, 0, count) == EMpTopologyError::None);
    assert(count == 0);
    limine_mp_info* duplicateBsp[] = {&bsp, &bsp};
    response.cpu_count = 2;
    response.cpus = duplicateBsp;
    assert(BuildApAssignments(&response, assignments, 2, count) ==
           EMpTopologyError::DuplicateLapicId);

    std::vector<limine_mp_info> manyCpus(257);
    std::vector<limine_mp_info*> pointers;
    for (QC::u32 i = 0; i < manyCpus.size(); ++i)
    {
        manyCpus[i].lapic_id = i + 10;
        manyCpus[i].processor_id = 10000 - i;
        pointers.push_back(&manyCpus[i]);
    }
    std::vector<FApAssignment> manyAssignments(255);
    response.bsp_lapic_id = manyCpus[211].lapic_id;
    response.cpu_count = 256;
    response.cpus = pointers.data();
    assert(BuildApAssignments(&response, manyAssignments.data(), manyAssignments.size(), count) ==
           EMpTopologyError::None);
    assert(count == 255);
    for (QC::usize i = 0; i < count; ++i)
        assert(manyAssignments[i].cpuIndex == i + 1 &&
               manyAssignments[i].cpu->lapic_id != response.bsp_lapic_id);
    response.cpu_count = 257;
    assert(BuildApAssignments(&response, manyAssignments.data(), manyAssignments.size(), count) ==
           EMpTopologyError::TooManyAps);
    assert(count == 0);
}
