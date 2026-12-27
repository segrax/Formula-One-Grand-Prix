#ifndef F1GP_RESULTS_H
#define F1GP_RESULTS_H

#include "menu_internal.h"

void result_digits(Byte *s);
void record_fastest_race_lap(Menus *m, const Session *s, const Timing *timing);
int result_team(const Drivers *drivers, unsigned driver);
void update_circuit_records(Menus *m);
void draw_results(Menus *m);
int season_driver_count(const Menus *m);
void draw_season(Menus *m);
int scoring_count(const Menus *m);
void draw_points(Menus *m);
bool won_championship(const Menus *m);
void draw_champion(Menus *m);

#endif
