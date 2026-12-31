/*
    Gpredict: Real-time satellite tracking and orbit prediction program

    Direct ICOM CI-V control over a serial port (bypassing hamlib/rigctld).

    CI-V frames have the form

        FE FE <to> <from> <command> [<data> ...] FD

    where <to> is the CI-V address of the radio, <from> is the address of
    the controller (0xE0). The radio answers with the addresses swapped;
    set commands are acknowledged with the command byte 0xFB (OK) or 0xFA
    (NG), read commands return the original command byte plus data.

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

#ifdef HAVE_CONFIG_H
#include <build-config.h>
#endif

#include <glib.h>
#include <glib/gi18n.h>
#include <string.h>

#ifndef _WIN32
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#endif

#include "icom-serial.h"
#include "sat-log.h"

#define CI_V_PREAMBLE       0xFE
#define CI_V_EOM            0xFD
#define CI_V_CTRL_ADDR      0xE0    /* address of the controller (us) */
#define CI_V_ACK            0xFB
#define CI_V_NAK            0xFA

#define CMD_SET_FREQ        0x05
#define CMD_GET_FREQ        0x03
#define CMD_SET_MODE        0x06
#define CMD_SELECT_VFO      0x07
#define CMD_FUNC            0x16    /* function command; sub 0x5A: satellite */
#define CMD_PTT             0x1C    /* sub command 0x00 */
#define CMD_DUPLEX          0x0F    /* sub 0x10: simplex, 0x11: DUP- */

#define RESPONSE_TIMEOUT_US 200000  /* 200 ms */
#define MAX_FRAME_LEN       32

#ifndef _WIN32
static speed_t baud_to_speed(gint baud)
{
    switch (baud)
    {
    case 1200:
        return B1200;
    case 2400:
        return B2400;
    case 4800:
        return B4800;
    case 9600:
        return B9600;
    case 19200:
        return B19200;
    case 38400:
        return B38400;
    case 57600:
        return B57600;
    case 115200:
        return B115200;
    case 230400:
        return B230400;
    default:
        sat_log_log(SAT_LOG_LEVEL_ERROR,
                    _("%s: Unsupported baud rate %d, using 115200."),
                    __func__, baud);
        return B115200;
    }
}
#endif

gint icom_serial_open(const gchar * device, gint baud)
{
#ifndef _WIN32
    struct termios  tio;
    speed_t         speed;
    gint            fd;

    if (device == NULL || device[0] == '\0')
        return -1;

    fd = open(device, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0)
    {
        sat_log_log(SAT_LOG_LEVEL_ERROR,
                    _("%s: Failed to open serial device %s: %s"), __func__,
                    device, g_strerror(errno));
        return -1;
    }

    if (tcgetattr(fd, &tio) < 0)
    {
        sat_log_log(SAT_LOG_LEVEL_ERROR,
                    _("%s: %s is not a serial device: %s"), __func__,
                    device, g_strerror(errno));
        close(fd);
        return -1;
    }

    speed = baud_to_speed(baud);

    /* raw mode, equivalent to cfmakeraw(), which is not available with
       all feature-test macros */
    tio.c_iflag &= ~(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR |
                     ICRNL | IXON);
    tio.c_oflag &= ~OPOST;
    tio.c_lflag &= ~(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
    tio.c_cflag &= ~(CSIZE | PARENB);
    tio.c_cflag |= CS8;
    tio.c_cflag |= (CLOCAL | CREAD);
#ifdef CRTSCTS
    tio.c_cflag &= ~CRTSCTS;
#endif
    tio.c_iflag &= ~(IXON | IXOFF | IXANY);
    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 0;

    cfsetispeed(&tio, speed);
    cfsetospeed(&tio, speed);

    if (tcsetattr(fd, TCSANOW, &tio) < 0)
    {
        sat_log_log(SAT_LOG_LEVEL_ERROR,
                    _("%s: Failed to configure serial device %s: %s"),
                    __func__, device, g_strerror(errno));
        close(fd);
        return -1;
    }

    tcflush(fd, TCIFLUSH);

    sat_log_log(SAT_LOG_LEVEL_INFO,
                _("%s: Serial device %s opened at %d baud"), __func__,
                device, baud);

    return fd;
#else
    (void)device;
    (void)baud;

    sat_log_log(SAT_LOG_LEVEL_ERROR,
                _("%s: Direct ICOM serial control is not supported on this "
                  "platform."), __func__);

    return -1;
#endif
}

void icom_serial_close(gint fd)
{
#ifndef _WIN32
    if (fd > 0)
        close(fd);
#else
    (void)fd;
#endif
}

#ifndef _WIN32
/*
 * Send one CI-V frame to the radio.
 */
static gboolean icom_send_frame(gint fd, gint civ_addr, const guint8 * payload,
                                gsize len)
{
    guint8  frame[MAX_FRAME_LEN];
    gsize   i = 0;
    gssize  written;

    if (len + 5 > sizeof(frame))
        return FALSE;

    /* discard stale input (e.g. leftovers from a previous command) */
    tcflush(fd, TCIFLUSH);

    frame[i++] = CI_V_PREAMBLE;
    frame[i++] = CI_V_PREAMBLE;
    frame[i++] = (guint8) civ_addr;
    frame[i++] = CI_V_CTRL_ADDR;
    memcpy(&frame[i], payload, len);
    i += len;
    frame[i++] = CI_V_EOM;

    written = write(fd, frame, i);
    if (written != (gssize) i)
    {
        sat_log_log(SAT_LOG_LEVEL_ERROR,
                    _("%s: Failed to write to serial device: %s"), __func__,
                    g_strerror(errno));
        return FALSE;
    }
    tcdrain(fd);

    return TRUE;
}

/*
 * Wait for the response to a command.
 *
 * The radio may echo our own frame back (depending on its "CI-V echo"
 * setting), so frames coming from the controller address are ignored.
 * Returns TRUE on OK/valid data, FALSE on timeout or NG.
 */
static gboolean icom_wait_response(gint fd, gint civ_addr, guint8 cmd,
                                   guint8 * data, gsize max, gsize * dlen)
{
    guint8  buf[256];
    gsize   have = 0;
    gint64  deadline = g_get_monotonic_time() + RESPONSE_TIMEOUT_US;

    if (dlen != NULL)
        *dlen = 0;

    while (g_get_monotonic_time() < deadline)
    {
        struct pollfd pfd = { fd, POLLIN, 0 };
        gssize        n;
        gsize         i = 0;

        if (poll(&pfd, 1, 50) > 0)
        {
            n = read(fd, buf + have, sizeof(buf) - have);
            if (n > 0)
                have += n;
        }

        /* scan for complete frames */
        while (i + 5 < have)
        {
            gsize   start, end, flen;
            guint8  from, to, rcmd;

            if (buf[i] != CI_V_PREAMBLE || buf[i + 1] != CI_V_PREAMBLE)
            {
                i++;
                continue;
            }

            start = i + 2;
            end = start;
            while (end < have && buf[end] != CI_V_EOM)
                end++;

            if (end >= have)
                break;          /* incomplete frame, wait for more bytes */

            flen = end - start; /* bytes between address and EOM */
            if (flen < 3)
            {
                i = end + 1;
                continue;
            }

            to = buf[start];       /* destination address */
            from = buf[start + 1]; /* source address */
            rcmd = buf[start + 2];

            if (to == CI_V_CTRL_ADDR && from == (guint8) civ_addr &&
                (rcmd == cmd || rcmd == CI_V_ACK || rcmd == CI_V_NAK))
            {
                gsize datalen = flen - 3;

                if (rcmd == CI_V_NAK)
                    sat_log_log(SAT_LOG_LEVEL_WARN,
                                _("%s: Radio rejected CI-V command 0x%02X "
                                  "(NG)."), __func__, cmd);

                if (data != NULL && dlen != NULL)
                {
                    if (datalen > max)
                        datalen = max;
                    memcpy(data, &buf[start + 3], datalen);
                    *dlen = datalen;
                }

                return (rcmd != CI_V_NAK);
            }

            i = end + 1;
        }

        /* drop consumed bytes */
        if (i > 0)
        {
            memmove(buf, buf + i, have - i);
            have -= i;
        }

        if (have >= sizeof(buf))
            have = 0;           /* garbage; start over */
    }

    sat_log_log(SAT_LOG_LEVEL_ERROR,
                _("%s: Timeout waiting for response to CI-V command 0x%02X."),
                __func__, cmd);

    return FALSE;
}

static gboolean icom_exchange(gint fd, gint civ_addr, const guint8 * payload,
                              gsize len, guint8 cmd, guint8 * data,
                              gsize max, gsize * dlen)
{
    if (!icom_send_frame(fd, civ_addr, payload, len))
        return FALSE;

    return icom_wait_response(fd, civ_addr, cmd, data, max, dlen);
}

/*
 * Encode a frequency as 5-byte BCD (10 Hz digits, least significant byte
 * first), as used by the CI-V frequency commands.
 */
static void freq_to_bcd(gdouble freq, guint8 * bcd)
{
    guint64 v = (guint64) (freq + 0.5);
    gint    i;

    for (i = 0; i < 5; i++)
    {
        bcd[i] = (guint8) ((v % 10) | (((v / 10) % 10) << 4));
        v /= 100;
    }
}

static gdouble bcd_to_freq(const guint8 * bcd)
{
    gdouble freq = 0.0;
    gdouble mul = 1.0;
    gint    i;

    for (i = 0; i < 5; i++)
    {
        freq += (bcd[i] & 0x0F) * mul;
        mul *= 10.0;
        freq += ((bcd[i] >> 4) & 0x0F) * mul;
        mul *= 10.0;
    }

    return freq;
}
#endif /* !_WIN32 */

gboolean icom_set_freq(gint fd, gint civ_addr, gdouble freq)
{
#ifndef _WIN32
    guint8 payload[6];

    payload[0] = CMD_SET_FREQ;
    freq_to_bcd(freq, &payload[1]);

    return icom_exchange(fd, civ_addr, payload, sizeof(payload), CMD_SET_FREQ,
                         NULL, 0, NULL);
#else
    (void)fd;
    (void)civ_addr;
    (void)freq;
    return FALSE;
#endif
}

gboolean icom_get_freq(gint fd, gint civ_addr, gdouble * freq)
{
#ifndef _WIN32
    guint8  payload[1] = { CMD_GET_FREQ };
    guint8  data[8];
    gsize   dlen = 0;

    if (freq == NULL)
        return FALSE;

    if (!icom_exchange(fd, civ_addr, payload, sizeof(payload), CMD_GET_FREQ,
                       data, sizeof(data), &dlen))
        return FALSE;

    if (dlen < 5)
        return FALSE;

    *freq = bcd_to_freq(data);

    return TRUE;
#else
    (void)fd;
    (void)civ_addr;
    (void)freq;
    return FALSE;
#endif
}

gboolean icom_set_ptt(gint fd, gint civ_addr, gboolean ptt)
{
#ifndef _WIN32
    guint8 payload[3];

    payload[0] = CMD_PTT;
    payload[1] = 0x00;
    payload[2] = ptt ? 0x01 : 0x00;

    return icom_exchange(fd, civ_addr, payload, sizeof(payload), CMD_PTT,
                         NULL, 0, NULL);
#else
    (void)fd;
    (void)civ_addr;
    (void)ptt;
    return FALSE;
#endif
}

gboolean icom_get_ptt(gint fd, gint civ_addr, gboolean * ptt)
{
#ifndef _WIN32
    guint8  payload[2] = { CMD_PTT, 0x00 };
    guint8  data[4];
    gsize   dlen = 0;

    if (ptt == NULL)
        return FALSE;

    if (!icom_exchange(fd, civ_addr, payload, sizeof(payload), CMD_PTT,
                       data, sizeof(data), &dlen))
        return FALSE;

    if (dlen < 1)
        return FALSE;

    *ptt = (data[0] != 0);

    return TRUE;
#else
    (void)fd;
    (void)civ_addr;
    (void)ptt;
    return FALSE;
#endif
}

gboolean icom_select_vfo(gint fd, gint civ_addr, gint vfo)
{
#ifndef _WIN32
    guint8 payload[2];

    payload[0] = CMD_SELECT_VFO;
    payload[1] = (guint8) vfo;

    return icom_exchange(fd, civ_addr, payload, sizeof(payload),
                         CMD_SELECT_VFO, NULL, 0, NULL);
#else
    (void)fd;
    (void)civ_addr;
    (void)vfo;
    return FALSE;
#endif
}

gboolean icom_exchange_main_sub(gint fd, gint civ_addr)
{
#ifndef _WIN32
    guint8 payload[2];

    payload[0] = CMD_SELECT_VFO;
    payload[1] = 0xB0;

    return icom_exchange(fd, civ_addr, payload, sizeof(payload),
                         CMD_SELECT_VFO, NULL, 0, NULL);
#else
    (void)fd;
    (void)civ_addr;
    return FALSE;
#endif
}

gboolean icom_set_mode(gint fd, gint civ_addr, gint mode, gint filter)
{
#ifndef _WIN32
    guint8 payload[3];

    payload[0] = CMD_SET_MODE;
    payload[1] = (guint8) mode;
    payload[2] = (guint8) filter;

    return icom_exchange(fd, civ_addr, payload, sizeof(payload), CMD_SET_MODE,
                         NULL, 0, NULL);
#else
    (void)fd;
    (void)civ_addr;
    (void)mode;
    (void)filter;
    return FALSE;
#endif
}

gboolean icom_set_sat_mode(gint fd, gint civ_addr, gboolean enable)
{
#ifndef _WIN32
    guint8 payload[3];

    /* Satellite mode is the function 0x16 with sub command 0x5A.
       (The IC-9700 CI-V guide lists it as 1A 05 00 5A, but the radio
       rejects that with NG; 16 5A is what actually works.) */
    payload[0] = CMD_FUNC;
    payload[1] = 0x5A;
    payload[2] = enable ? 0x01 : 0x00;

    return icom_exchange(fd, civ_addr, payload, sizeof(payload), CMD_FUNC,
                         NULL, 0, NULL);
#else
    (void)fd;
    (void)civ_addr;
    (void)enable;
    return FALSE;
#endif
}

gboolean icom_set_duplex(gint fd, gint civ_addr, gboolean enable)
{
#ifndef _WIN32
    guint8 payload[2] = { CMD_DUPLEX, enable ? 0x11 : 0x10 };

    return icom_exchange(fd, civ_addr, payload, sizeof(payload), CMD_DUPLEX,
                         NULL, 0, NULL);
#else
    (void)fd;
    (void)civ_addr;
    (void)enable;
    return FALSE;
#endif
}

gboolean icom_get_sat_mode(gint fd, gint civ_addr, gboolean * enable)
{
#ifndef _WIN32
    guint8  payload[2] = { CMD_FUNC, 0x5A };
    guint8  data[8];
    gsize   dlen = 0;
    gsize   i;
    guint8  value = 0;
    gboolean found = FALSE;

    if (enable == NULL)
        return FALSE;

    if (!icom_exchange(fd, civ_addr, payload, sizeof(payload), CMD_FUNC,
                       data, sizeof(data), &dlen))
        return FALSE;

    /* The answer contains the sub command followed by its value; find
       the value belonging to sub command 0x5A. */
    for (i = 0; i + 1 < dlen; i++)
    {
        if (data[i] == 0x5A)
        {
            value = data[i + 1];
            found = TRUE;
            break;
        }
    }

    if (!found && dlen > 0)
        value = data[dlen - 1];

    *enable = (value != 0);

    return TRUE;
#else
    (void)fd;
    (void)civ_addr;
    (void)enable;
    return FALSE;
#endif
}
