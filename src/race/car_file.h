#ifndef F1GP_CAR_FILE_H
#define F1GP_CAR_FILE_H

#include "opponents.h"
#include "driving.h"

/* Geometry comes from init_axles. Only the mutable fields are read back. */
void transfer_driving(bool saving, uint8_t globals[0x152], Driving *drive);

/* $6b120. Use once before decoding a car saved with the pit overlay. */
bool normalize_road(uint8_t record[192], const Circuit *c, uint32_t base);

/* The caller supplies the unswapped road addresses and ai->practice.
   Physical order (+66) and the player steering state (+9c) belong to
   the session. The per-driver results table supplies elapsed lap time. */
bool transfer_car_record(bool saving, uint8_t record[192], SessionCar *v, Opponent *ai, Lap *lap,
                         const Circuit *c, uint32_t bss, uint32_t elapsed, uint8_t *turn_count);
#endif
