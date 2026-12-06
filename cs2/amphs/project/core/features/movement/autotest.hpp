#pragma once

// In-game movement autotest (2026-10-15). Compiled ONLY with AMPHS_AUTOTEST
// (`build.bat autotest` -> amphs-autotest.dll); the ship amphs.dll has none of
// it. Armed by the file %TEMP%\amphs_autotest.go, results in
// %TEMP%\amphs_autotest.json and "[autotest]" lines in amphs_init.log.
// Include after core/systems/systems.hpp (systems::input::usercmd is nested).
#ifdef AMPHS_AUTOTEST
namespace features::movement::autotest {
    // Frame stage 12 (runs with no pawn too): arming, server setup, team join.
    void on_frame( );
    // create_move, after capture_prestate and before every movement feature.
    void on_create_move( systems::input::usercmd* cmd );
}
#endif
