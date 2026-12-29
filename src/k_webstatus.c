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
#include "k_vote.h"
#include "k_webstatus.h"
#include "p_tick.h"
#include "r_skins.h"
#include "w_wad.h"
#include "z_zone.h"

#define CHECK_SECONDS 1 // how often to look for changes
#define ALIVE_SECONDS 10 // rewrite at least this often, so a reader can spot a stale file

static char status[65536]; // a full server in the middle of a vote needs about half of this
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

// Which file something is in, and where in there
static void AddLump(const char *what, lumpnum_t lumpnum)
{
	const UINT16 wad = WADFILENUM(lumpnum), lump = LUMPNUM(lumpnum);

	if (lumpnum == LUMPERROR || wad >= numwadfiles || lump >= wadfiles[wad]->numlumps)
		return;

	Add(",\"%sfile\":", what);
	AddString(wadfiles[wad]->filename);
	Add(",\"%slump\":", what);
	AddString(wadfiles[wad]->lumpinfo[lump].fullname);
	Add(",\"%sindex\":%d", what, lump);
}

// Where to find the character's icons, and the color to draw them in. The web page
// reads the pictures itself, since a dedicated server has no graphics loaded.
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

	if (sprdef->spriteframes)
	{
		if (sprdef->numframes > FACE_RANK)
			AddLump("icon", sprdef->spriteframes[FACE_RANK].lumppat[0]);
		if (sprdef->numframes > FACE_MINIMAP)
			AddLump("mini", sprdef->spriteframes[FACE_MINIMAP].lumppat[0]);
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

// A map's name, title, and where it is, so the web page can read its picture.
// Every part starts with a comma.
static void AddMap(INT32 mapnum)
{
	const mapheader_t *header;
	char *title;

	if (mapnum < 0 || mapnum >= nummapheaders || (header = mapheaderinfo[mapnum]) == NULL)
		return;

	if (header->lumpname)
	{
		Add(",\"map\":");
		AddString(header->lumpname);
	}

	title = G_BuildMapTitle(mapnum + 1);
	if (title)
	{
		Add(",\"title\":");
		AddString(title);
		Z_Free(title);
	}

	AddLump("map", header->lumpnum);
}

// The maps being voted on, and who voted for which
static void AddVote(void)
{
	boolean first = true;
	INT32 i;

	Add(",\"votemaps\":[");
	for (i = 0; i < VOTE_NUM_LEVELS; i++)
	{
		Add("%s{\"encore\":%s,\"struck\":%s", i ? "," : "",
			(g_voteLevels[i][1] & VOTE_MOD_ENCORE) ? "true" : "false",
			g_votes_striked[i] ? "true" : "false");
		AddMap(g_voteLevels[i][0]);
		Add("}");
	}

	Add("],\"votes\":[");
	for (i = 0; i < VOTE_TOTAL; i++)
	{
		if (g_votes[i] < 0 || g_votes[i] >= VOTE_NUM_LEVELS)
			continue;
		if (i != VOTE_SPECIAL && !playeringame[i])
			continue;

		Add("%s{\"vote\":%d", first ? "" : ",", g_votes[i]);
		first = false;

		if (i != VOTE_SPECIAL)
		{
			Add(",\"name\":");
			AddString(player_names[i]);
			if (players[i].skin >= 0 && players[i].skin < numskins)
				AddIcon(&players[i]);
		}
		Add("}");
	}
	Add("]");

	// g_pickedVote is whose vote won, not which map
	if (g_pickedVote >= 0 && g_pickedVote < VOTE_TOTAL
		&& g_votes[g_pickedVote] >= 0 && g_votes[g_pickedVote] < VOTE_NUM_LEVELS)
		Add(",\"picked\":%d", g_votes[g_pickedVote]);
}

// The build, and what is being played
static void AddServer(void)
{
	Add("{\"version\":");
	AddString(VERSIONSTRING);
	Add(",\"branch\":");
	AddString(compbranch);
	Add(",\"revision\":");
	AddString(comprevision);
	Add(",\"built\":");
	AddString(compdate);

	if (gametype >= 0 && gametype < numgametypes && gametypes[gametype])
	{
		Add(",\"gametype\":");
		AddString(gametypes[gametype]->name);
	}

	Add(",\"gear\":%d", gamespeed + 1);
	Add(",\"state\":\"%s\"",
		gamestate == GS_LEVEL ? "level" :
		gamestate == GS_INTERMISSION ? "intermission" :
		gamestate == GS_VOTING ? "voting" :
		gamestate == GS_WAITINGPLAYERS ? "waiting" : "other");

	if (gamestate == GS_LEVEL)
	{
		static time_t mapstarted = 0;
		static tic_t lasttime = 0;
		static UINT8 still = 0;
		const time_t started = time(NULL) - (time_t)(leveltime / TICRATE);

		// The clock stops when the server is paused, or idling with nobody on
		if (leveltime != lasttime)
			still = 0;
		else if (still < 2)
			still++;
		lasttime = leveltime;

		if (still >= 2)
			Add(",\"stoppedat\":%u", (unsigned)(leveltime / TICRATE));
		else
		{
			// As the time it started, so the status only changes when the game does
			if (started > mapstarted + 1 || started < mapstarted - 1)
				mapstarted = started;
			Add(",\"mapstarted\":%ld", (long)mapstarted);
		}
	}

	Add(",\"encore\":%s", encoremode ? "true" : "false");
	AddMap(gamemap - 1);

	if (gamestate == GS_VOTING)
		AddVote();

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
	INT32 i, bots = 0;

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
		if (!playeringame[i])
			continue;
		if (players[i].bot)
		{
			bots++;
			continue;
		}
		if (!first)
			Add(",");
		first = false;
		AddPlayer(i);
	}
	Add("],\"bots\":%d,\"server\":", bots);
	AddServer();
	Add("}\n");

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
