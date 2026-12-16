#ifdef NDEBUG
#undef NDEBUG
#endif
#include "api.h"
#include <cassert>
#include <vector>
int main() {
  std::vector<ss::input::Event> out;
  ss::custom_input_api::Session api([&](const ss::input::Event& e){out.push_back(e);});
  ss::input::Event key; key.type=ss::input::kKey; key.a=26; key.b=1;
  assert(!api.submit(1,key,0));
  api.grant(7,100);
  assert(!api.submit(8,key,101));
  assert(api.submit(7,key,102));
  api.tick(703);
  assert(!api.active()); assert(out.size()==2); assert(out.back().b==0);
  api.grant(9,1000); assert(!api.submit(9,key,999)); api.revoke();
  // The viewer may recover a lost key/button press using only kState.
  ss::input::Held held;
  held.note(key);
  held.note({ss::input::kButton, ss::input::kForward, 1});
  for (bool timeout : {false,true}) {
    out.clear();
    api.grant(9,1100);
    assert(api.submit(9,held.state(),1101));
    if (timeout) api.tick(1702); else api.revoke();
    api.revoke();
    assert(out.size()==3 && !api.active());
    assert(out[1].type==ss::input::kButton && out[1].a==ss::input::kForward && !out[1].b);
    assert(out[2].type==ss::input::kKey && out[2].a==key.a && !out[2].b);
  }
  out.clear();
  api.grant(9,2000);
  assert(api.submit(9,key,2001));
  assert(api.submit(9,{ss::input::kState},2002));
  api.revoke();
  assert(out.size()==2); // An empty snapshot already released the key.
}
