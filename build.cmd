@echo off
setlocal
cd /d "%~dp0"
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
if not defined VSCMD_VER for /f "usebackq delims=" %%i in (`vswhere -latest -products * -property installationPath`) do call "%%i\Common7\Tools\VsDevCmd.bat" -arch=x64 -no_logo
if errorlevel 1 exit /b 1
if not defined VSCMD_VER (
    echo Cannot find Visual Studio with the C++ tools.
    exit /b 1
)
cd /d "%~dp0"
if not exist build\obj mkdir build\obj
set "cc=cl /nologo /std:c17 /W4 /O2 /D_CRT_SECURE_NO_WARNINGS /Isrc /Isrc\race /Isrc\frontend /Isrc\circuits"
%cc% /Fo:build\obj\ /Fe:build\f1gp.exe src\windows.c src\wave.c src\file_window.c src\window_checks.c src\frontend\celebration.c src\data_file.c src\patches.c src\launcher.c src\camera.c src\circuits\mirrors.c src\game_file.c src\race\car_file.c src\menu.c src\options.c src\setup.c src\requester.c src\results.c src\season_file.c src\files.c src\race\event.c src\race\standings.c src\race\session.c src\race\driving.c src\race\contact.c src\race\turns.c src\race\service.c src\race\pit.c src\race\opponents.c src\race\timing.c src\race\sound.c src\race\replay.c src\cockpit.c src\pit_display.c src\messages.c src\pit_monitor.c src\cars.c src\circuits\scenery.c src\circuits\view.c src\frontend\frontend.c src\frontend\audio.c src\frontend\drivers.c src\circuits\circuit.c src\race\powertrain.c user32.lib gdi32.lib comdlg32.lib winmm.lib /link /subsystem:windows
if errorlevel 1 exit /b 1
if /i "%1"=="--test" call :tests %2
if errorlevel 1 exit /b 1
call "%~dp0package.cmd"
exit /b %errorlevel%

:tests
if not exist build\tests mkdir build\tests
start "" /wait "%CD%\build\f1gp.exe" --test
if errorlevel 1 exit /b 1
echo Window, intro, navigation and circuit loading passed.
set "cc=%cc% /Fo:build\tests\"
set "obj=build\obj"
set "game=%obj%\launcher.obj %obj%\camera.obj %obj%\mirrors.obj %obj%\game_file.obj %obj%\car_file.obj %obj%\menu.obj %obj%\data_file.obj %obj%\patches.obj %obj%\options.obj %obj%\setup.obj %obj%\requester.obj %obj%\results.obj %obj%\season_file.obj %obj%\standings.obj %obj%\drivers.obj %obj%\frontend.obj %obj%\audio.obj %obj%\event.obj %obj%\files.obj %obj%\powertrain.obj %obj%\circuit.obj %obj%\view.obj %obj%\cockpit.obj %obj%\pit_display.obj %obj%\messages.obj %obj%\pit_monitor.obj %obj%\cars.obj %obj%\scenery.obj %obj%\session.obj %obj%\driving.obj %obj%\contact.obj %obj%\turns.obj %obj%\service.obj %obj%\pit.obj %obj%\opponents.obj %obj%\timing.obj %obj%\sound.obj %obj%\replay.obj"
%cc% /Fe:build\tests\launcher.exe tests\reference\launcher.c tests\reference\test_launcher.c
if errorlevel 1 exit /b 1
build\tests\launcher.exe || exit /b 1
%cc% /Fe:build\tests\frontend.exe tests\test_frontend.c %obj%\frontend.obj %obj%\data_file.obj %obj%\patches.obj %obj%\audio.obj %obj%\drivers.obj
if errorlevel 1 exit /b 1
build\tests\frontend.exe || exit /b 1
%cc% /Fe:build\tests\celebration.exe tests\test_celebration.c %obj%\frontend.obj %obj%\data_file.obj %obj%\patches.obj %obj%\audio.obj %obj%\celebration.obj
if errorlevel 1 exit /b 1
build\tests\celebration.exe || exit /b 1
%cc% /Fe:build\tests\menu.exe tests\test_menu.c %obj%\menu.obj %obj%\data_file.obj %obj%\patches.obj %obj%\options.obj %obj%\setup.obj %obj%\requester.obj %obj%\results.obj %obj%\season_file.obj %obj%\standings.obj %obj%\drivers.obj %obj%\event.obj %obj%\files.obj %obj%\powertrain.obj
if errorlevel 1 exit /b 1
build\tests\menu.exe || exit /b 1
%cc% /Fe:build\tests\season_file.exe tests\test_season_file.c %obj%\menu.obj %obj%\data_file.obj %obj%\patches.obj %obj%\options.obj %obj%\setup.obj %obj%\requester.obj %obj%\results.obj %obj%\season_file.obj %obj%\standings.obj %obj%\drivers.obj %obj%\event.obj %obj%\files.obj %obj%\powertrain.obj
if errorlevel 1 exit /b 1
build\tests\season_file.exe || exit /b 1
%cc% /Fe:build\tests\setup.exe tests\test_setup.c %obj%\menu.obj %obj%\data_file.obj %obj%\patches.obj %obj%\options.obj %obj%\setup.obj %obj%\requester.obj %obj%\results.obj %obj%\season_file.obj %obj%\standings.obj %obj%\drivers.obj %obj%\event.obj %obj%\files.obj %obj%\powertrain.obj
if errorlevel 1 exit /b 1
build\tests\setup.exe || exit /b 1
%cc% /Fe:build\tests\files.exe tests\test_files.c %obj%\drivers.obj %obj%\patches.obj %obj%\files.obj
if errorlevel 1 exit /b 1
build\tests\files.exe || exit /b 1
%cc% /Fe:build\tests\cockpit.exe tests\test_cockpit.c %obj%\cockpit.obj %obj%\data_file.obj %obj%\patches.obj %obj%\pit_display.obj %obj%\messages.obj %obj%\pit_monitor.obj %obj%\powertrain.obj
if errorlevel 1 exit /b 1
build\tests\cockpit.exe || exit /b 1
%cc% /Fe:build\tests\drive.exe tests\test_drive.c %game%
if errorlevel 1 exit /b 1
build\tests\drive.exe || exit /b 1
%cc% /Fe:build\tests\game_file.exe tests\test_game_file.c %game%
if errorlevel 1 exit /b 1
build\tests\game_file.exe || exit /b 1
%cc% /Fe:build\tests\championship.exe tests\test_championship.c %game%
if errorlevel 1 exit /b 1
build\tests\championship.exe || exit /b 1
%cc% /Fe:build\tests\car_file.exe tests\test_car_file.c %obj%\car_file.obj %obj%\patches.obj
if errorlevel 1 exit /b 1
build\tests\car_file.exe || exit /b 1
%cc% /Fe:build\tests\view.exe tests\test_view.c %obj%\circuit.obj %obj%\data_file.obj %obj%\patches.obj %obj%\powertrain.obj %obj%\view.obj
if errorlevel 1 exit /b 1
build\tests\view.exe || exit /b 1
%cc% /Fe:build\tests\cars.exe tests\test_cars.c %obj%\cars.obj %obj%\circuit.obj %obj%\data_file.obj %obj%\patches.obj %obj%\view.obj %obj%\powertrain.obj
if errorlevel 1 exit /b 1
build\tests\cars.exe || exit /b 1
%cc% /Fe:build\tests\sound.exe tests\test_sound.c %obj%\sound.obj %obj%\patches.obj %obj%\powertrain.obj
if errorlevel 1 exit /b 1
build\tests\sound.exe || exit /b 1
%cc% /Fe:build\tests\scenery.exe tests\test_scenery.c %obj%\scenery.obj %obj%\cars.obj %obj%\circuit.obj %obj%\data_file.obj %obj%\patches.obj %obj%\view.obj %obj%\powertrain.obj
if errorlevel 1 exit /b 1
build\tests\scenery.exe || exit /b 1
%cc% /Fe:build\tests\field.exe tests\test_field.c %obj%\sound.obj %obj%\turns.obj %obj%\service.obj %obj%\pit.obj %obj%\opponents.obj %obj%\timing.obj %obj%\session.obj %obj%\event.obj %obj%\driving.obj %obj%\circuit.obj %obj%\data_file.obj %obj%\patches.obj %obj%\view.obj %obj%\powertrain.obj
if errorlevel 1 exit /b 1
build\tests\field.exe || exit /b 1
%cc% /Fe:build\tests\standings.exe tests\test_standings.c %obj%\standings.obj %obj%\patches.obj
if errorlevel 1 exit /b 1
build\tests\standings.exe || exit /b 1
%cc% /Fe:build\tests\replay.exe tests\test_replay.c %obj%\replay.obj %obj%\cockpit.obj %obj%\data_file.obj %obj%\patches.obj %obj%\pit_display.obj %obj%\messages.obj %obj%\pit_monitor.obj %obj%\sound.obj %obj%\powertrain.obj
if errorlevel 1 exit /b 1
build\tests\replay.exe || exit /b 1
if /i not "%1"=="--compare" exit /b 0
set PYTHONDONTWRITEBYTECODE=1
%cc% /Fe:build\tests\test_circuit.exe tests\test_circuit.c %obj%\circuit.obj %obj%\data_file.obj %obj%\patches.obj %obj%\powertrain.obj
if errorlevel 1 exit /b 1
%cc% /Fe:build\tests\registers.exe tests\amiga\registers.c %obj%\data_file.obj %obj%\patches.obj
if errorlevel 1 exit /b 1
%cc% /LD /Fe:build\tests\compare.dll %obj%\sound.obj %obj%\powertrain.obj %obj%\event.obj %obj%\session.obj %obj%\driving.obj %obj%\contact.obj %obj%\car_file.obj %obj%\turns.obj %obj%\service.obj %obj%\pit.obj %obj%\opponents.obj %obj%\timing.obj %obj%\circuit.obj %obj%\data_file.obj %obj%\patches.obj %obj%\view.obj %obj%\cars.obj %obj%\scenery.obj %obj%\cockpit.obj %obj%\pit_display.obj %obj%\messages.obj %obj%\pit_monitor.obj /link /export:init_race_sound /export:trackside_sound /export:pit_gun_shake /export:update_view_sound /export:play_skid /export:set_race_mute /export:set_race_pause /export:suspend_race_sound /export:race_audio /export:load_cockpit /export:draw_cockpit /export:update_instruments /export:update_messages /export:draw_messages /export:draw_lap_messages /export:draw_pit_display /export:advance_pit_monitor /export:advance_pit_signs /export:stand_sprite /export:pit_monitor_position /export:load_horizon /export:draw_backdrop /export:project_field /export:view_car_turns /export:draw_world /export:draw_external_world /export:classify_race /export:init_timing /export:update_times /export:race_positions /export:view_pits /export:view_pits_from /export:view_road /export:view_draw /export:view_suspension /export:view_camera /export:view_trackside_wall /export:view_project /export:celebration_flag /export:signal_incident /export:check_marshal_flags /export:update_flagged_traffic /export:update_traffic /export:update_opponent /export:update_opponent_with_sound /export:update_pit_opponent /export:practice_entry /export:order_practice /export:qualifying_grid /export:practice_return /export:enter_pit_lane /export:pit_route /export:transfer_car_record /export:normalize_road /export:update_turns /export:update_wear /export:advance_stopwatch /export:race_service /export:practice_service /export:pit_call /export:check_recovery /export:check_slipstream /export:select_tyres /export:monitor_request /export:circuit_load /export:init_session /export:player_input /export:request_repairs /export:player_recovery /export:view_racing_line /export:joystick_input /export:sample_stick /export:start_engine /export:advance_clock /export:update_start /export:road_position /export:steer_on_road /export:tyre_surface /export:retirement_controls /export:cars_overlap /export:resolve_contact /export:damage_effects /export:advance_debris /export:car_contacts /export:wall_contact /export:straight_wall_distance /export:start_season /export:prepare_event /export:make_grid /export:select_session /IMPLIB:build\tests\compare.lib /export:setup_performance /export:blend_steering /export:latched_steering /export:projected_steering /export:update_powertrain /export:read_controls /export:update_sound_car /export:init_axles /export:solve_tyre_forces /export:integrate_motion /export:load_drive_tables /export:reset_drive_frame /export:car_direction /export:steer_direction
if errorlevel 1 exit /b 1
%cc% /LD /Fe:build\tests\frames.dll tests\race_frame.c %game% /link /export:race_frame /export:race_camera /export:race_camera_keys /export:race_queued_view /export:empty_camera /export:race_mirrors /export:timed_standings /export:race_marshals /export:race_effects /IMPLIB:build\tests\frames.lib
if errorlevel 1 exit /b 1
for %%t in (menus frontend celebration circuits physics steering sound performance events driving session practice view instruments opponents marshals timing contact pit service turns car_file game_file frames world championship) do (
    python tests\amiga\%%t.py || exit /b 1
)
exit /b 0
