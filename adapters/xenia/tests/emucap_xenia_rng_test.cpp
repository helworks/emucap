#include "emucap_xenia_scheduler.h"
#include <array>
#include <cassert>
#include <iostream>
using emucap_xenia::Scheduler;
int main(){
  Scheduler a,b;a.Register(1,0,8,true);b.Register(1,0,8,true);a.Enter(1);b.Enter(1);
  std::array<uint8_t,16> whole{},split{};
  auto before=a.SemanticWords();
  a.RandomBytes(whole.data(),whole.size());
  b.RandomBytes(split.data(),3);b.RandomBytes(split.data()+3,13);
  assert(whole==split);assert(a.SemanticWords()==b.SemanticWords());
  assert(a.SemanticWords()!=before);assert(a.Now()==0);
  const std::array<uint8_t,8> expected={0xaf,0xcd,0x1d,0x7b,0x39,0xa8,0x20,0xe2};
  assert(std::equal(expected.begin(),expected.end(),whole.begin()));
  assert(!std::equal(whole.begin(),whole.begin()+8,whole.begin()+8));
  a.Leave(1);b.Leave(1);
  std::cout<<"emucap_xenia_rng_test: ok\n";
}
