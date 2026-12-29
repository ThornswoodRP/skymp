// Thornswood #6201. PapyrusUpdateWay, the way for the Papyrus call behind the
// 'update' event (PapyrusTESModPlatform.cpp), over a stand-in VM that runs a
// call, throws one away, or holds one.
#include "PapyrusUpdateWay.h"
#include <cstdint>
#include <iostream>

static int failed = 0;
static void Check(const char* name, bool ok)
{
  std::cout << (ok ? "PASS " : "FAIL ") << name << "\n";
  if (!ok)
    ++failed;
}

int main()
{
  int a = 0, b = 0, c = 0; // three calls, by address
  {
    PapyrusUpdateWay way;
    Check("the way starts open", way.Open());
    way.Send(&a, 10);
    Check("a call on its way shuts it", !way.Open());
    auto ran = way.End(&a, 30);
    Check("the call running opens it", ran.wasOnItsWay && way.Open());
    Check("and says how long it waited", ran.waited == 20);
    Check("the VM letting go of it after it ran does nothing",
          !way.End(&a, 40).wasOnItsWay && way.Open());
  }
  {
    // 15 Nov: a load threw the call away with no load event after it. The
    // way stayed shut, so no 'update' event came again.
    PapyrusUpdateWay way;
    way.Send(&a, 0);
    auto thrown = way.End(&a, 500); // the VM lets go of it, unrun
    Check("a call thrown away opens the way", thrown.wasOnItsWay);
    Check("so the next frame sends the next call", way.Open());
    way.Send(&b, 501);
    Check("which shuts it again", !way.Open());
  }
  {
    PapyrusUpdateWay way;
    way.Send(&a, 0);
    way.End(&a, 5);
    way.Send(&b, 6);
    Check("an old call ending late leaves the new one on its way",
          !way.End(&a, 7).wasOnItsWay && !way.Open());
    Check("the new one still opens it", way.End(&b, 9).wasOnItsWay);
    Check("a call never sent opens nothing", !way.End(&c, 10).wasOnItsWay);
  }
  {
    // 25 Nov (#6885): after a quit to the main menu one call waited for good.
    PapyrusUpdateWay way;
    way.Send(&a, 0);
    Check("a call that has not ended keeps the way shut", !way.Open());
    Check("its end still opens it, however late",
          way.End(&a, 600002).wasOnItsWay && way.Open());
  }
  return failed ? 1 : 0;
}
