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
#include "command.h"
#include "console.h"
#include "i_net.h"
#include "k_profiles.h"
#include "k_pwrlv.h"
#include "k_serverstats.h"
#include "k_vote.h"
#include "k_webstatus.h"
#include "m_cond.h"
#include "p_tick.h"
#include "r_skins.h"
#include "w_wad.h"
#include "z_zone.h"

#define CHECK_SECONDS 1 // how often to look for changes
#define ALIVE_SECONDS 10 // rewrite at least this often, so a reader can spot a stale file

static char status[65536]; // a full server in the middle of a vote needs about half of this
static size_t length;
static FILE *listfile = NULL; // set while writing the list of maps, which can be much longer

static void Add(const char *fmt, ...)
{
	va_list args;
	int written;

	if (listfile)
	{
		va_start(args, fmt);
		vfprintf(listfile, fmt, args);
		va_end(args);
		return;
	}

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

#define MAXMUTED 256

static struct
{
	UINT8 key[PUBKEYLENGTH];
	char address[64]; // only for guests, who all have the same key
} muted[MAXMUTED];
static size_t nummuted = 0;

static void MuteIdentity(INT32 playernum, UINT8 *key, char *address)
{
	const char *full;
	char *port;

	memcpy(key, players[playernum].public_key, PUBKEYLENGTH);
	address[0] = '\0';

	if (PR_IsKeyGuest(key) && playernode[playernum] != UINT8_MAX
		&& I_GetNodeAddress && (full = I_GetNodeAddress(playernode[playernum])) != NULL)
	{
		strlcpy(address, full, 64);
		port = strrchr(address, ':');
		if (port)
			*port = '\0';
	}
}

// Where they are in the list of muted players, or -1
static INT32 FindMuted(INT32 playernum)
{
	UINT8 key[PUBKEYLENGTH];
	char address[64];
	size_t i;

	MuteIdentity(playernum, key, address);
	for (i = 0; i < nummuted; i++)
	{
		if (!memcmp(muted[i].key, key, PUBKEYLENGTH) && !strcmp(muted[i].address, address))
			return (INT32)i;
	}
	return -1;
}

boolean K_IsChatMuted(INT32 playernum)
{
	return nummuted > 0 && FindMuted(playernum) != -1;
}

static void ChatMute(boolean mute)
{
	INT32 playernum, i;

	if (COM_Argc() < 2)
	{
		CONS_Printf("%s <playername/playernum>: %s\n", COM_Argv(0),
			mute ? "stop a player from using text chat" : "let a player use text chat again");
		return;
	}

	if (!server || !netgame)
	{
		CONS_Printf("Only the server can use this.\n");
		return;
	}

	playernum = nametonum(COM_Argv(1));
	if (playernum == -1 || !playeringame[playernum] || players[playernum].bot)
		return;

	i = FindMuted(playernum);
	if (mute && i == -1)
	{
		if (nummuted >= MAXMUTED)
		{
			CONS_Printf("Too many players are muted.\n");
			return;
		}
		MuteIdentity(playernum, muted[nummuted].key, muted[nummuted].address);
		nummuted++;
	}
	else if (!mute && i != -1)
		muted[i] = muted[--nummuted];

	CONS_Printf("%s %s use text chat.\n", player_names[playernum], mute ? "can't" : "can");
}

void Command_ChatMute(void)
{
	ChatMute(true);
}

void Command_ChatUnmute(void)
{
	ChatMute(false);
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

	Add(",\"muted\":%s,\"voicemuted\":%s",
		K_IsChatMuted(i) ? "true" : "false",
		(player->pflags2 & PF2_SERVERMUTE) ? "true" : "false");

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

	Add(",\"gear\":%d,\"gearset\":%d", gamespeed + 1, cv_kartspeed.value + 1);
	Add(",\"nominated\":[");
	{
		boolean first = true;
		INT32 i;

		for (i = 0; i < numnominated; i++)
		{
			const mapheader_t *header = nominatedmaps[i] < nummapheaders ? mapheaderinfo[nominatedmaps[i]] : NULL;

			if (!header || !header->lumpname)
				continue;
			if (!first)
				Add(",");
			AddString(header->lumpname);
			first = false;
		}
	}
	Add("]");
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

// Every map the server can change to, for the web console's list
static void WriteMapList(const char *statuspath)
{
	char path[1024], temp[1040];
	const char *slash = strrchr(statuspath, '/');
	const int folder = slash ? (int)(slash - statuspath) + 1 : 0;
	boolean first = true, good;
	INT32 i, j;

	if (snprintf(path, sizeof path, "%.*sweb-maps.json", folder, statuspath) >= (int)sizeof path)
		return;
	snprintf(temp, sizeof temp, "%s.new", path);

	listfile = fopen(temp, "w");
	if (!listfile)
		return;

	Add("{\"maps\":[");
	for (i = 0; i < nummapheaders; i++)
	{
		const mapheader_t *header = mapheaderinfo[i];
		boolean any = false;

		if (!header || !header->lumpname || header->lumpnum == LUMPERROR
			|| (header->menuflags & LF2_HIDEINMENU))
			continue;

		for (j = 0; j < numgametypes && gametypes[j]; j++)
		{
			// GTR_NOMP is the tutorial, which locks all of these commands
			if (!(header->typeoflevel & gametypes[j]->tol) || (gametypes[j]->rules & GTR_NOMP))
				continue;
			if (!any)
				Add("%s{\"modes\":[", first ? "" : ",\n");
			else
				Add(",");
			AddString(gametypes[j]->name);
			any = true;
		}
		if (!any)
			continue;

		first = false;
		Add("],\"locked\":%s", M_MapLocked(i + 1) ? "true" : "false");
		AddMap(i);
		Add("}");
	}
	Add("]}\n");

	good = !ferror(listfile);
	if (fclose(listfile) != 0)
		good = false;
	listfile = NULL;
	if (good)
		rename(temp, path);
}

void K_UpdateWebStatus(void)
{
	static INT32 listedmap = -1;
	static UINT16 listedwads = 0;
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

	// Add-ons bring maps, and playing can unlock some
	if (listedwads != numwadfiles || listedmap != gamemap)
	{
		listedwads = numwadfiles;
		listedmap = gamemap;
		WriteMapList(path);
	}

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
