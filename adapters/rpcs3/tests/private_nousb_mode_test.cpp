#include "private_nousb.h"
#include <cstdlib>
#include <iostream>
static_assert(noexcept(emucap_rpcs3::private_nousb::guest_unavailable_v1()));
int main(int argc,char** argv) {
  if(argc!=2)return 2;
  const bool unavailable=emucap_rpcs3::private_nousb::guest_unavailable_v1();
  if(unavailable!=(argv[1][0]=='1'))return 1;
  std::cout<<"reject_only="<<unavailable<<"; no Native capability\n";
}
