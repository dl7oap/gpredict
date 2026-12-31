/*
    Gpredict: Real-time satellite tracking and orbit prediction program

    Direct ICOM CI-V control over a serial port (bypassing hamlib/rigctld).

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program; if not, visit http://www.fsf.org/
*/

#ifndef ICOM_SERIAL_H
#define ICOM_SERIAL_H 1

#include <glib.h>

/*
 * Open the serial device at the given baud rate.
 *
 * Returns the file descriptor (>= 0) on success or -1 on error.
 */
gint icom_serial_open(const gchar * device, gint baud);

/*
 * Close a serial device previously opened with icom_serial_open().
 */
void icom_serial_close(gint fd);

/*
 * Set the operating frequency (in Hz) of the currently selected VFO.
 */
gboolean icom_set_freq(gint fd, gint civ_addr, gdouble freq);

/*
 * Read the frequency (in Hz) of the currently selected VFO.
 */
gboolean icom_get_freq(gint fd, gint civ_addr, gdouble * freq);

/*
 * Set (ptt = TRUE) or clear (ptt = FALSE) PTT.
 */
gboolean icom_set_ptt(gint fd, gint civ_addr, gboolean ptt);

/*
 * Read the current PTT state.
 */
gboolean icom_get_ptt(gint fd, gint civ_addr, gboolean * ptt);

/*
 * Set the operating mode of the currently selected VFO. mode is a CI-V
 * mode code, e.g. 0x00 (LSB), 0x01 (USB), 0x03 (CW) or 0x05 (FM).
 * filter is the IF filter width (1 = FIL1, 2 = FIL2, 3 = FIL3).
 */
gboolean icom_set_mode(gint fd, gint civ_addr, gint mode, gint filter);

/*
 * Select the VFO used by subsequent commands. vfo is a CI-V VFO code,
 * e.g. 0x00 (A), 0x01 (B), 0xD0 (MAIN) or 0xD1 (SUB).
 */
gboolean icom_select_vfo(gint fd, gint civ_addr, gint vfo);

/*
 * Exchange the MAIN and SUB bands (CI-V 07 B0).
 */
gboolean icom_exchange_main_sub(gint fd, gint civ_addr);

/*
 * Enable or disable the satellite mode of the radio.
 */
gboolean icom_set_sat_mode(gint fd, gint civ_addr, gboolean enable);

/*
 * Read the current satellite mode state of the radio.
 */
gboolean icom_get_sat_mode(gint fd, gint civ_addr, gboolean * enable);

/*
 * Set the repeater duplex mode: FALSE = simplex (0F 10),
 * TRUE = DUP- (0F 11).
 */
gboolean icom_set_duplex(gint fd, gint civ_addr, gboolean enable);

#endif /* ICOM_SERIAL_H */
