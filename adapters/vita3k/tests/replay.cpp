#include "emucap_vita_replay.h"
#include <cassert>
using namespace emucap_vita_replay;
int main() {
    std::vector<Event> events{{0,0,0x4000,{}},{2,1,0x81000000,{1,2,3}},{2,0,0,{}}};
    auto bytes=encode(5,77,events);
    uint64_t frame=0,digest=0; std::vector<Event> decoded; std::string error;
    assert(decode(bytes,frame,digest,decoded,error));
    assert(frame==5 && digest==77 && decoded.size()==3 && decoded[1].data==events[1].data);
    for (size_t n=0;n<bytes.size();++n) {
        std::vector<uint8_t> short_input(bytes.begin(),bytes.begin()+n);
        assert(!decode(short_input,frame,digest,decoded,error));
    }
    bytes.push_back(0); assert(!decode(bytes,frame,digest,decoded,error)); bytes.pop_back();
    events[1].frame=6; assert(!decode(encode(5,77,events),frame,digest,decoded,error));
    events[1].frame=2; events[1].address=UINT32_MAX;
    assert(!decode(encode(5,77,events),frame,digest,decoded,error));
    events[1].address=0x81000000; events[0].address=0x80000000;
    assert(!decode(encode(5,77,events),frame,digest,decoded,error));
    events[0].address=0x4000; events[2].kind=2;
    assert(!decode(encode(5,77,events),frame,digest,decoded,error));
}
