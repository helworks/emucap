#pragma once
#include "native_spu_vertical.h"
namespace emucap_rpcs3::native_spu_vertical {
// This is a transfer-byte event, not a synthetic MFC command/tag completion.
class DmaBytes {
 struct State;std::unique_ptr<State> state_;
public:
 DmaBytes(spu_thread*,const spu_mfc_cmd&,uint8_t*);
 ~DmaBytes() noexcept;
 DmaBytes(const DmaBytes&)=delete;DmaBytes&operator=(const DmaBytes&)=delete;
};
}
