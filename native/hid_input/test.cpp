#ifdef NDEBUG
#undef NDEBUG
#endif
#include "hid_reports.h"
#include <cassert>
int main(){
 ss::hid::Reports r;ss::input::Event e;
 e.type=ss::input::kMoveRel;e.a=50000;e.b=-50000;assert(r.apply(e));assert(r.mouse.dx==32767&&r.mouse.dy==-32768);
 r.clearTransient();assert(!r.mouse.dx&&!r.mouse.dy);
 e.type=ss::input::kButton;e.a=1;e.b=1;assert(r.apply(e));assert(r.mouse.buttons==1);
 e.type=ss::input::kKey;e.a=26;e.b=1;assert(r.apply(e));assert(r.keyboard.usages[0]==26);
 e.a=0xe1;assert(r.apply(e));assert(r.keyboard.modifiers==2);
 r.releaseAll();assert(!r.mouse.buttons&&!r.keyboard.modifiers&&!r.keyboard.usages[0]);
 e.type=ss::input::kButton;e.a=6;assert(!r.apply(e));

 // A periodic snapshot must leave every previously pressed button unchanged.
 for(int i=ss::input::kLeft; i<=ss::input::kForward; ++i) {
   ss::input::Held h;
   ss::input::Event button{ss::input::kButton, i, 1};
   h.note(button);
   assert(r.apply(button));
   const auto before=r.mouse.buttons;
   assert(before==(1u<<(i-1)));
   assert(r.apply(h.state()) && r.mouse.buttons==before);
   h.clear();
   assert(r.apply(h.state()) && r.mouse.buttons==0);
 }
}
