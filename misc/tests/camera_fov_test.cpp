// The angles sp.setCameraFOV takes (Thornswood #7200): only an angle above 0
// and below 180 degrees reaches the player camera. CameraFov.h has no game
// types, so this runs the same check the platform runs.
#include "CameraFov.h"
#include <cstdio>
#include <limits>

int failed = 0;
#define CHECK(x)                                                              \
  do {                                                                        \
    if (!(x)) {                                                               \
      ++failed;                                                               \
      std::printf("FAIL line %d: %s\n", __LINE__, #x);                        \
    }                                                                         \
  } while (0)

int main()
{
  // The Settings page's range and the game's own default.
  CHECK(CameraFov::IsValid(60));
  CHECK(CameraFov::IsValid(65));
  CHECK(CameraFov::IsValid(90));
  CHECK(CameraFov::IsValid(140));
  CHECK(CameraFov::IsValid(0.5));
  CHECK(CameraFov::IsValid(179.5));

  // No frustum at these.
  CHECK(!CameraFov::IsValid(0));
  CHECK(!CameraFov::IsValid(-1));
  CHECK(!CameraFov::IsValid(180));
  CHECK(!CameraFov::IsValid(360));
  CHECK(!CameraFov::IsValid(std::numeric_limits<double>::quiet_NaN()));
  CHECK(!CameraFov::IsValid(std::numeric_limits<double>::infinity()));
  CHECK(!CameraFov::IsValid(-std::numeric_limits<double>::infinity()));

  // #4642. A camera reset copies the two configured angles independently.
  // Installing a preference changes both inputs. A temporary zoom does not.
  CameraFov::Preference preference;
  float world = 80.f, arms = 74.f, liveWorld = world, liveArms = arms;
  CameraFov::Lenses defaults{ &world, &arms };
  CameraFov::Lenses camera{ &liveWorld, &liveArms };
  CHECK(!preference.Active());
  preference.Clear(defaults, camera);
  CHECK(world == 80 && arms == 74 && liveWorld == 80 && liveArms == 74);

  CHECK(!preference.Set(90, { &world, nullptr }, camera));
  CHECK(!preference.Set(90, { &world, &world }, camera));
  CHECK(!preference.Set(0, defaults, camera));
  CHECK(!preference.Set(180, defaults, camera));
  CHECK(!preference.Set(std::numeric_limits<float>::quiet_NaN(), defaults, camera));
  CHECK(!preference.Active());
  CHECK(world == 80 && arms == 74 && liveWorld == 80 && liveArms == 74);

  CHECK(preference.Set(95, defaults, camera));
  CHECK(world == 95 && arms == 95 && liveWorld == 95 && liveArms == 95);
  liveWorld = 31;
  CHECK(preference.Set(95, defaults, camera));
  CHECK(liveWorld == 31);
  liveWorld = world;
  liveArms = arms;
  CHECK(liveWorld == 95 && liveArms == 95);
  CHECK(preference.Set(103, defaults, camera));
  CHECK(!preference.Set(-1, defaults, camera));
  CHECK(!preference.Set(85, { nullptr, &arms }, camera));
  CHECK(preference.Active() && world == 103 && arms == 103);
  CHECK(!preference.Clear({ &world, nullptr }, camera));
  CHECK(!preference.Clear({ &world, &world }, camera));
  CHECK(preference.Active() && world == 103 && arms == 103);
  CHECK(liveWorld == 103 && liveArms == 103);
  CHECK(preference.Clear(defaults, camera));
  CHECK(!preference.Active());
  CHECK(world == 80 && arms == 74 && liveWorld == 80 && liveArms == 74);

  // A free or zoomed camera keeps its own angles. A different writer's
  // change to one default must also survive release of the preference.
  liveWorld = 48;
  CHECK(preference.Set(88, defaults, {}));
  CHECK(world == 88 && arms == 88 && liveWorld == 48 && liveArms == 74);
  world = 91;
  liveArms = 88;
  preference.Clear(defaults, camera);
  CHECK(world == 91 && arms == 74 && liveWorld == 48 && liveArms == 74);
  CHECK(preference.Set(110, defaults, camera));
  preference.Clear(defaults, {});
  CHECK(world == 91 && arms == 74 && !preference.Active());

  CHECK(preference.Set(98, defaults, camera));
  world = 84;
  CHECK(preference.Set(100, defaults, camera));
  CHECK(preference.Clear(defaults, camera));
  CHECK(world == 84 && arms == 74 && liveWorld == 84 && liveArms == 74);
  CHECK(preference.Clear({}, {}));

  // A reload can replace both backing settings while the requested angle
  // stays the same. Keep the reloaded values for the next release.
  CHECK(preference.Set(95, defaults, camera));
  world = 78;
  arms = 75;
  CHECK(preference.Set(95, defaults, camera));
  CHECK(world == 95 && arms == 95);
  CHECK(preference.Clear(defaults, camera));
  CHECK(world == 78 && arms == 75 && liveWorld == 78 && liveArms == 75);

  if (failed) {
    std::printf("%d failed\n", failed);
    return 1;
  }
  std::printf("camera field of view: all passed\n");
  return 0;
}
