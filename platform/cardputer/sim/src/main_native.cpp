#include <SDL2/SDL.h>
#include <stdio.h>
#include <unistd.h>

#include <lgfx/v1/platforms/sdl/Panel_sdl.hpp>

#include "app.h"

// On a desktop the SDL panel owns the event loop on the main thread and runs
// the app on another one.
namespace {

int userFunction(bool *running)
{
	simSetup();
	while (*running && simLoop()) {
	}
	if (*running) {
		// A scripted run (--quit-after) has written every frame it was asked
		// for, so it leaves at once with _exit: no destructors and no SDL
		// teardown. Closing SDL from here raced M5GFX's debugger probe thread,
		// which calls SDL_GetTicks after SDL_Quit and crashed about one run in
		// ten with SIGSEGV after "sim: done", failing a run that had passed.
		// Calling exit() instead runs global destructors while the main thread
		// is still rendering, which is worse.
		fflush(nullptr);
		_exit(0);
	}
	return 0;
}

}  // namespace

int main(int argc, char **argv)
{
	simArgs(argc, argv);
#if defined(__APPLE__)
	SDL_SetHint(SDL_HINT_MAC_BACKGROUND_APP, "0");
#endif
	return lgfx::Panel_sdl::main(userFunction, 128);
}
