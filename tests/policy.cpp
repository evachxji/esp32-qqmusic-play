#include <cassert>
#include <cstdio>
#include "power_policy.hpp"

int main() {
    using Action = PowerPolicy::Action;
    PowerPolicy p;
    auto sample = [&](int64_t ms, bool down=false, bool input=false) {
        return p.sample(ms,down,input);
    };
    assert(sample(0)==Action::none);
    assert(sample(119999)==Action::none);
    assert(sample(120000)==Action::idle);
    p.woke(125000);
    assert(sample(125010,true)==Action::none);
    assert(sample(126000,true)==Action::none);
    assert(sample(126010)==Action::none);
    assert(sample(126020,true)==Action::none);
    assert(sample(126040)==Action::none);
    assert(sample(126300,true)==Action::none);
    assert(sample(126400)==Action::none);
    assert(sample(126900,true)==Action::none);
    assert(sample(126950,true)==Action::none);
    assert(sample(127000)==Action::none);
    assert(sample(127030)==Action::button);
    p.woke(130000);
    assert(sample(130005)==Action::none);
    assert(sample(131000,true)==Action::none);
    assert(sample(131010)==Action::none);
    assert(sample(131050)==Action::none);
    assert(sample(131500,true)==Action::none);
    assert(sample(134000,true)==Action::none);
    assert(sample(134100)==Action::none);
    assert(sample(134140)==Action::none);
    assert(sample(254100,false,true)==Action::none);
    assert(sample(374099)==Action::none);
    assert(sample(374100)==Action::idle);
    PowerPolicy boot;
    assert(boot.sample(100,true,false)==Action::none);
    assert(boot.sample(700,false,false)==Action::none);
    assert(boot.sample(740,false,false)==Action::none);
    PowerPolicy lp;
    assert(lp.sample(0, false, false) == PowerPolicy::Action::none);
    assert(lp.sample(1000, true, false) == PowerPolicy::Action::none);
    assert(lp.sample(3900, true, false) == PowerPolicy::Action::none);
    assert(lp.sample(4000, true, false) == PowerPolicy::Action::shutdown);
    assert(lp.sample(4200, true, false) == PowerPolicy::Action::none);
    assert(lp.sample(4300, false, false) == PowerPolicy::Action::none);
    assert(lp.sample(4350, false, false) == PowerPolicy::Action::none);
    assert(lp.sample(5000, true, false) == PowerPolicy::Action::none);
    assert(lp.sample(7990, true, false) == PowerPolicy::Action::none);
    assert(lp.sample(8010, true, false) == PowerPolicy::Action::shutdown);
    PowerPolicy short2;
    assert(short2.sample(0, false, false) == PowerPolicy::Action::none);
    assert(short2.sample(400, true, false) == PowerPolicy::Action::none);
    assert(short2.sample(450, true, false) == PowerPolicy::Action::none);
    assert(short2.sample(1200, false, false) == PowerPolicy::Action::none);
    assert(short2.sample(1240, false, false) == PowerPolicy::Action::button); // 800ms click still short
    PowerPolicy mid;
    assert(mid.sample(0, false, false) == PowerPolicy::Action::none);
    assert(mid.sample(400, true, false) == PowerPolicy::Action::none);
    assert(mid.sample(450, true, false) == PowerPolicy::Action::none);
    assert(mid.sample(2300, false, false) == PowerPolicy::Action::none);
    assert(mid.sample(2350, false, false) == PowerPolicy::Action::none); // 1.9s dead zone, no click
    puts("PASS: idle boundary, activity, boot hold, short/long press, bounce, wake release guard");
}

