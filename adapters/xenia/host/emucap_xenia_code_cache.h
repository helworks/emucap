// Checked native JIT allocation, independent of guest clocks and native arrival.
#pragma once
#include <algorithm>
#include <cstddef>
#include <limits>
#include <stdexcept>
namespace emucap_xenia {
inline size_t CodeCacheReserveEnd(size_t offset,size_t bytes,size_t limit) {
  if(offset>limit || bytes>std::numeric_limits<size_t>::max()-15)
    throw std::length_error("Xenia JIT code cache reservation overflow");
  size_t aligned=(bytes+15)&~size_t(15);
  if(aligned>limit-offset)throw std::length_error("Xenia JIT code cache exhausted before placement");
  return offset+aligned;
}
template<class Commit>
size_t CodeCacheCommitEnd(size_t required,size_t current,size_t limit,Commit commit) {
  constexpr size_t page=4096,chunk=16*1024*1024;
  if(limit>std::numeric_limits<size_t>::max()-(page-1))throw std::length_error("invalid JIT cache window");
  size_t mapped=(limit+page-1)&~(page-1);
  if(required>limit || current>mapped)throw std::length_error("JIT commit exceeds reserved window");
  if(required<=current)return current;
  if(required>std::numeric_limits<size_t>::max()-(chunk-1))throw std::length_error("JIT commit size overflow");
  size_t next=std::min((required+chunk-1)&~(chunk-1),mapped);
  if(!commit(next))throw std::runtime_error("Xenia JIT code cache commit failed before copy");
  return next;
}
} // namespace emucap_xenia
