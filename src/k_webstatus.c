// DR. ROBOTNIK'S RING RACERS
//-----------------------------------------------------------------------------
// This program is free software distributed under the
// terms of the GNU General Public License, version 2.
// See the 'LICENSE' file for more details.
//-----------------------------------------------------------------------------
/// \file  k_webstatus.c
/// \brief McTophia: player list for the web console

#include <stdarg.h>
#include <time.h>

#include "doomdef.h"
#include "doomstat.h"
#include "d_clisrv.h"
#include "d_netcmd.h"
#include "g_game.h"
#include "i_net.h"
#include "k_profiles.h"
#include "k_pwrlv.h"
#include "k_serverstats.h"
#include "k_webstatus.h"
#include "r_skins.h"
#include "w_wad.h"

#define CHECK_SECONDS 2 // how often to look for changes
#define ALIVE_SECONDS 10 // rewrite at least this often, so a reader can spot a stale file

static char status[32768]; // MAXPLAYERS entries need about half of this
static size_t length;

static void Add(const char *fmt, ...)
{
	va_list args;
	int written;

	if (length >= sizeof status)
		return;

	va_start(args, fmt);
	written = vsnprintf(status + length, sizeof status - length, fmt, args);
	va_end(args);

	length = (written < 0) ? sizeof status : length + (size_t)written;
}

// Writes a quoted JSON string
static void AddString(const char *text)
{
	const unsigned char *c;

	Add("\"");
	for (c = (const unsigned char *)text; *c; c++)
	{
		if (*c == '"' || *c == '\\' || *c < ' ' || *c > '~')
			Add("\\u%04x", *c);
		else
			Add("%c", *c);
	}
	Add("\"");
}

// Where to find the character's icon, and the color to draw it in. The web page
// reads the picture itself, since a dedicated server has no graphics loaded.
static void AddIcon(const player_t *player)
{
	const skin_t *skin = skins[player->skin];
	const spritedef_t *sprdef = &skin->sprites[SPR2_XTRA];
	INT32 i;

	if (player->skincolor > SKINCOLOR_NONE && player->skincolor < numskincolors)
	{
		const skincolor_t *color = &skincolors[player->skincolor];

		Add(",\"color\":");
		AddString(color->name);
		Add(",\"rampstart\":%d,\"ramp\":[", skin->starttranscolor);
		for (i = 0; i < COLORRAMPSIZE; i++)
			Add(i ? ",%d" : "%d", color->ramp[i]);
		Add("]");
	}

	if (sprdef->numframes > FACE_RANK && sprdef->spriteframes)
	{
		const lumpnum_t lumpnum = sprdef->spriteframes[FACE_RANK].lumppat[0];
		const UINT16 wad = WADFILENUM(lumpnum), lump = LUMPNUM(lumpnum);

		if (lumpnum != LUMPERROR && wad < numwadfiles && lump < wadfiles[wad]->numlumps)
		{
			Add(",\"iconfile\":");
			AddString(wadfiles[wad]->filename);
			Add(",\"iconlump\":");
			AddString(wadfiles[wad]->lumpinfo[lump].fullname);
			Add(",\"iconindex\":%d", lump);
		}
	}
}

static void AddPlayer(INT32 i)
{
	const player_t *player = &players[i];
	const UINT8 node = playernode[i];
	const SINT8 pwrtype = K_UsingPowerLevels();
	const char *address = NULL;

	Add("{\"num\":%d,\"name\":", i);
	AddString(player_names[i]);

	Add(",\"character\":");
	if (player->skin >= 0 && player->skin < numskins)
	{
		AddString(skins[player->skin]->realname);
		AddIcon(player);
	}
	else
		Add("null");

	Add(",\"spectator\":%s,\"admin\":%s",
		player->spectator ? "true" : "false",
		IsPlayerAdmin(i) ? "true" : "false");

	if (node != UINT8_MAX)
	{
		Add(",\"node\":%d", node);
		if (I_GetNodeAddress && (address = I_GetNodeAddress(node)) != NULL)
		{
			Add(",\"address\":");
			AddString(address);
		}
	}

	if (pwrtype != PWRLV_DISABLED)
		Add(",\"pwr\":%d", clientpowerlevels[i][pwrtype]);

	Add(",\"games\":%u,\"rrid\":", (unsigned)SV_GetStatsByPlayerIndex(i)->finishedrounds);
	AddString(GetPrettyRRID(player->public_key, true));
	Add("}");
}

void K_UpdateWebStatus(void)
{
	static const char *path = NULL;
	static boolean checked = false;
	static char previous[sizeof status];
	static time_t lastcheck = 0, lastwrite = 0;

	const time_t now = time(NULL);
	char temp[1024];
	boolean first = true;
	FILE *f;
	INT32 i;

	if (!checked)
	{
		path = getenv("RR_STATUS_FILE");
		checked = true;
	}

	if (!path || !path[0] || !server || !netgame)
		return;

	if (now >= lastcheck && now - lastcheck < CHECK_SECONDS)
		return;
	lastcheck = now;

	length = 0;
	Add("{\"max\":%d,\"players\":[", min(MAXPLAYERS-1, cv_maxconnections.value));
	for (i = 0; i < MAXPLAYERS; i++)
	{
		if (!playeringame[i] || players[i].bot)
			continue;
		if (!first)
			Add(",");
		first = false;
		AddPlayer(i);
	}
	Add("]}\n");

	if (length >= sizeof status)
		return; // never write a cut-off list

	if (!strcmp(status, previous) && now >= lastwrite && now - lastwrite < ALIVE_SECONDS)
		return;

	// Write a new file and swap it in, so a reader never sees half a list
	if (snprintf(temp, sizeof temp, "%s.new", path) >= (int)sizeof temp)
		return;
	f = fopen(temp, "w");
	if (!f)
		return;
	i = (fwrite(status, 1, length, f) == length);
	if (fclose(f) != 0 || !i || rename(temp, path) != 0)
		return;

	strcpy(previous, status);
	lastwrite = now;
}
