// Independent Native passive preparation. Not wired to public save/load.
#pragma once
#include "emucap_rpcs3_kernel.h"
#include "emucap_rpcs3_spu_group.h"
#include "emucap_rpcs3_spu_device.h"
namespace emucap_rpcs3::native_spu_passive {
struct Lease {
 uint64_t generation=0;
 // Must retain physical FXO+IDM+object/code lifetimes and every SPU/PPU-HLE/
 // MMIO/DMA/reservation producer until return. No default proof is supplied.
 std::function<bool(uint64_t,std::string&)> verify;
 spu_device::ReservationReader reservation;
};
struct Result {
 std::vector<kernel::State> event_queues;
 std::vector<spu_group::State> groups;
 std::vector<spu_device::State> devices;
};
bool capture(const Lease&,Result&,std::string&);
}
