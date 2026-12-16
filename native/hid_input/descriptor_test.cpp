#ifdef NDEBUG
#undef NDEBUG
#endif
#include "hid_descriptor.h"
#include <cassert>
int main(){
 ss::hid::Reports r;
 ss::input::Event e{};
 e.type=ss::input::kMoveRel;e.a=-321;e.b=500;
 assert(r.apply(e));
 auto m=ss::hid::encodeMouse(r.mouse);
 assert(m.size()==7&&m[0]==1&&m[2]==0xbf&&m[3]==0xfe&&m[4]==0xf4&&m[5]==0x01);
 e.type=ss::input::kKey;e.a=26;e.b=1;assert(r.apply(e));
 auto k=ss::hid::encodeKeyboard(r.keyboard);
 assert(k.size()==9&&k[0]==2&&k[3]==26);
 r.releaseAll();m=ss::hid::encodeMouse(r.mouse);k=ss::hid::encodeKeyboard(r.keyboard);
 assert(m[1]==0&&k[3]==0);
 static_assert(sizeof(ss::hid::kReportDescriptor)>80);
}
