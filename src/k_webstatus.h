// DR. ROBOTNIK'S RING RACERS
//-----------------------------------------------------------------------------
// This program is free software distributed under the
// terms of the GNU General Public License, version 2.
// See the 'LICENSE' file for more details.
//-----------------------------------------------------------------------------
/// \file  k_webstatus.h
/// \brief McTophia: player list for the web console

#ifndef __K_WEBSTATUS__
#define __K_WEBSTATUS__

#ifdef __cplusplus
extern "C" {
#endif

// Keeps the file named by the environment variable RR_STATUS_FILE up to date
// with who is connected. Does nothing if that isn't set.
void K_UpdateWebStatus(void);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
