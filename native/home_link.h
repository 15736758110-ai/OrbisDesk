/* SPDX-License-Identifier: MIT */
/* PS4 Home-screen tiles for games (docs/HOME_TILES.md): the formats shared by the forwarder title
 * (native/home_link_forwarder.c), the manager inside OrbisDesk (native/home_link_manager.c) and the start of
 * native/wine_hardware.c. Plain C with no console calls, checked on the host by tests/test_home_link_host.py.
 *
 * A tile is an installed forwarder title with its own title ID (HL_TITLE_PREFIX and 5 digits), and that ID is all
 * it knows. Started from Home, it writes a request naming itself and launches OrbisDesk. OrbisDesk resolves the
 * game from its own record of that tile, written when the tile was made, and never from the request. It starts
 * the game as the main program, through next.txt and next-context.txt, as a program started from the desktop
 * (W043, W262). A session marker makes leaving the game go back to PS4 Home instead of the desktop. */
#ifndef HOME_LINK_H
#define HOME_LINK_H

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifndef HL_DIR                              /* a host test points it elsewhere */
#define HL_DIR "/data/orbisdesk/home-links"
#endif
#define HL_REQUEST HL_DIR "/request"            /* written by a forwarder, claimed once by OrbisDesk */
#define HL_SESSION HL_DIR "/session"            /* a tile's game is running: leaving it goes back to Home */
#define HL_TILES HL_DIR "/tiles"                /* <tile>.txt: OrbisDesk's record of each tile it made */
/* a forwarder package copied out of /app0 for the installer, as HL_STAGING/OrbisDesk-Tile-<tile>.pkg. The installer
 * takes only the PS4's package folder: /data/orbisdesk/home-links/staging gave "[BGFT] ERROR: invalid content_url"
 * (0x80990004, 05.21/05.22), the same package installed from /data/pkg. It is named to the installer as the system
 * sees it, HL_STAGING_SYSTEM. */
#define HL_STAGING "/data/pkg"
#define HL_STAGING_SYSTEM "/user/data/pkg"
#define HL_STAGED_PREFIX "OrbisDesk-Tile-"
#define HL_ORBISDESK_TITLE "ORBW00002"
#define HL_TITLE_PREFIX "ORBL"
#define HL_REQUEST_VERSION 1u
#define HL_TILE_VERSION 1u
#define HL_REQUEST_TTL 120          /* seconds a request stays valid: OrbisDesk reads it within seconds of the launch */
#define HL_REQUEST_SKEW 30          /* seconds a request may be ahead of OrbisDesk's clock */
#define HL_MAX_ARGS 16              /* as next.txt (pw_hw_switch_program, W265) */
#define HL_PATH 300                 /* a line of next.txt (W265) */
#define HL_COMMAND 1024

enum hl_status
{
    HL_OK = 0,
    HL_BAD_FORMAT,      /* a line without '=', an unknown or missing key, a value too long or with control characters */
    HL_BAD_VERSION,
    HL_BAD_TILE,        /* not HL_TITLE_PREFIX and 5 digits: OrbisDesk's, a probe's or a commercial ID never pass */
    HL_BAD_ID,          /* the request ID: 8 to 32 lowercase hex digits */
    HL_STALE,
    HL_FUTURE,
    HL_BAD_PATH,        /* not an absolute Windows path on a drive letter */
    HL_TOO_MANY,        /* more arguments than next.txt takes */
};

static inline const char *hl_status_name( int status )
{
    static const char *const names[] = { "ok", "bad_format", "bad_version", "bad_tile", "bad_id", "stale", "future",
                                         "bad_path", "too_many" };
    return status >= 0 && status < (int)(sizeof(names) / sizeof(names[0])) ? names[status] : "unknown";
}

/* 1 for HL_TITLE_PREFIX followed by 5 digits, not all zero */
static inline int hl_tile_id_valid( const char *id )
{
    if (!id || strlen( id ) != 9 || strncmp( id, HL_TITLE_PREFIX, 4 )) return 0;
    for (int i = 4; i < 9; i++) if (id[i] < '0' || id[i] > '9') return 0;
    return strcmp( id + 4, "00000" ) != 0;
}

/* the tile ID of slot n (1-based) */
static inline int hl_tile_id( unsigned slot, char out[10] )
{
    if (!slot || slot > 99999) return 0;
    snprintf( out, 10, HL_TITLE_PREFIX "%05u", slot );
    return 1;
}

/* the content ID of a tile's package: IV0000-<tile>_00- and a 16-character label, 36 characters in all */
static inline int hl_content_id( const char *tile, char out[37] )
{
    if (!hl_tile_id_valid( tile )) return 0;
    snprintf( out, 37, "IV0000-%s_00-ORBISDESKLK%s", tile, tile + 4 );
    return strlen( out ) == 36;
}

/* ---- param.sfo: the forwarder's own title ID ---- */

static inline unsigned hl_le16( const unsigned char *p ) { return p[0] | (unsigned)p[1] << 8; }
static inline unsigned long hl_le32( const unsigned char *p )
{
    return p[0] | (unsigned long)p[1] << 8 | (unsigned long)p[2] << 16 | (unsigned long)p[3] << 24;
}

/* TITLE_ID of a param.sfo image; 1 when present (UTF-8, 9 characters) and a tile ID */
static inline int hl_sfo_title_id( const unsigned char *sfo, size_t size, char out[10] )
{
    unsigned long keys, data, count;
    if (size < 20 || memcmp( sfo, "\0PSF", 4 )) return 0;
    keys = hl_le32( sfo + 8 );
    data = hl_le32( sfo + 12 );
    count = hl_le32( sfo + 16 );
    if (keys > size || data > size || count > (size - 20) / 16) return 0;
    for (unsigned long i = 0; i < count; i++)
    {
        const unsigned char *entry = sfo + 20 + 16 * i;
        unsigned long key = keys + hl_le16( entry ), length = hl_le32( entry + 4 ), offset = data + hl_le32( entry + 12 );
        if (key >= size || !memchr( sfo + key, 0, size - key )) return 0;
        if (strcmp( (const char *)sfo + key, "TITLE_ID" )) continue;
        if (hl_le16( entry + 2 ) != 0x0204 || offset > size || length > size - offset || length < 10 || sfo[offset + 9])
            return 0;
        memcpy( out, sfo + offset, 10 );
        return hl_tile_id_valid( out );
    }
    return 0;
}

/* ---- key=value text ---- */

/* 1 when value has no control characters (newline included) and fits size with its terminator */
static inline int hl_value_ok( const char *value, size_t size )
{
    size_t n = strlen( value );
    if (n >= size) return 0;
    for (size_t i = 0; i < n; i++) if ((unsigned char)value[i] < 0x20 || value[i] == 0x7f) return 0;
    return 1;
}

/* the next line of text as key and value, pointing into text (modified); 0 at the end, -1 for a line without '=' */
static inline int hl_next_pair( char **text, char **key, char **value )
{
    char *line, *end, *eq;
    while (**text == '\n' || **text == '\r') (*text)++;
    if (!**text) return 0;
    line = *text;
    end = strchr( line, '\n' );
    if (end) { *end = 0; *text = end + 1; } else *text = line + strlen( line );
    if (end && end > line && end[-1] == '\r') end[-1] = 0;
    eq = strchr( line, '=' );
    if (!eq || eq == line) return -1;
    *eq = 0;
    *key = line;
    *value = eq + 1;
    return 1;
}

static inline int hl_unsigned( const char *value, unsigned long max, unsigned long *out )
{
    char *end;
    if (*value < '0' || *value > '9') return 0;
    *out = strtoul( value, &end, 10 );
    return !*end && *out <= max;
}

/* ---- the forwarder's request ---- */

struct hl_request
{
    unsigned version;
    char id[33];
    char tile[10];
    long long time;     /* seconds since 1970, time(NULL) on both sides */
};

static inline int hl_request_id_valid( const char *id )
{
    size_t n = strlen( id );
    if (n < 8 || n > 32) return 0;
    for (size_t i = 0; i < n; i++) if (!((id[i] >= '0' && id[i] <= '9') || (id[i] >= 'a' && id[i] <= 'f'))) return 0;
    return 1;
}

static inline int hl_request_format( const struct hl_request *r, char *out, size_t size )
{
    int n = snprintf( out, size, "version=%u\nrequest=%s\ntile=%s\ntime=%lld\n", r->version, r->id, r->tile, r->time );
    return n > 0 && (size_t)n < size;
}

/* HL_OK, or why not; text is modified. The form only: hl_request_check compares the time with now. */
static inline int hl_request_parse( char *text, struct hl_request *r )
{
    char *key, *value, *end;
    unsigned long number;
    int got, seen = 0;
    memset( r, 0, sizeof(*r) );
    while ((got = hl_next_pair( &text, &key, &value )) > 0)
    {
        if (!strcmp( key, "version" ) && !(seen & 1))
        {
            if (!hl_unsigned( value, 1000, &number )) return HL_BAD_FORMAT;
            r->version = (unsigned)number; seen |= 1;
        }
        else if (!strcmp( key, "request" ) && !(seen & 2))
        {
            if (!hl_value_ok( value, sizeof(r->id) )) return HL_BAD_ID;
            strcpy( r->id, value ); seen |= 2;
        }
        else if (!strcmp( key, "tile" ) && !(seen & 4))
        {
            if (!hl_value_ok( value, sizeof(r->tile) )) return HL_BAD_TILE;
            strcpy( r->tile, value ); seen |= 4;
        }
        else if (!strcmp( key, "time" ) && !(seen & 8))
        {
            if (*value < '0' || *value > '9') return HL_BAD_FORMAT;
            r->time = strtoll( value, &end, 10 );
            if (*end) return HL_BAD_FORMAT;
            seen |= 8;
        }
        else return HL_BAD_FORMAT;
    }
    if (got < 0 || seen != 15) return HL_BAD_FORMAT;
    if (r->version != HL_REQUEST_VERSION) return HL_BAD_VERSION;
    if (!hl_request_id_valid( r->id )) return HL_BAD_ID;
    if (!hl_tile_id_valid( r->tile )) return HL_BAD_TILE;
    return HL_OK;
}

static inline int hl_request_check( const struct hl_request *r, long long now )
{
    if (r->time > now + HL_REQUEST_SKEW) return HL_FUTURE;
    if (now - r->time > HL_REQUEST_TTL) return HL_STALE;
    return HL_OK;
}

/* ---- OrbisDesk's record of a tile ---- */

struct hl_tile
{
    unsigned version;
    char tile[10];
    unsigned long appid;            /* the game's ID: a Steam app ID, or a non-Steam game's NonSteamId (kind) */
    unsigned kind;                  /* HL_KIND_STEAM, or HL_KIND_NON_STEAM ("kind=nonsteam" in the record) */
    char name[128];
    char exe[HL_PATH];              /* what the game's desktop shortcut starts (Windows path) */
    char args[HL_COMMAND];          /* its arguments, as one command line */
    char dir[HL_PATH];              /* its working directory; empty: the EXE's own folder */
};

/* 1 for an absolute Windows path on a drive letter ("X:\..."), with no ".." component */
static inline int hl_windows_path_ok( const char *path )
{
    size_t n = strlen( path );
    if (n < 4 || !((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) || path[1] != ':'
        || path[2] != '\\' || !hl_value_ok( path, HL_PATH ))
        return 0;
    if (strstr( path, "\\..\\" ) || (n >= 3 && !strcmp( path + n - 3, "\\.." ))) return 0;
    return 1;
}

/* What a record's appid names. A Steam game's record has no kind line (every record before non-Steam tiles is
 * one); a non-Steam game's says kind=nonsteam, and its ID is native/steam/steam_nonsteam.h's NonSteamId, top bit
 * set, which no Steam app ID has. The kind must agree with the ID, so the two can never be taken for each other. */
#define HL_KIND_STEAM 0u
#define HL_KIND_NON_STEAM 1u
#define HL_NON_STEAM_BIT 0x80000000UL
static inline unsigned hl_kind_of( unsigned long id ) { return (id & HL_NON_STEAM_BIT) ? HL_KIND_NON_STEAM : HL_KIND_STEAM; }

static inline int hl_tile_format( const struct hl_tile *t, char *out, size_t size )
{
    int n = snprintf( out, size, "version=%u\ntile=%s\nappid=%lu\n%sname=%s\nexe=%s\nargs=%s\ndir=%s\n", t->version, t->tile,
                      t->appid, t->kind == HL_KIND_NON_STEAM ? "kind=nonsteam\n" : "", t->name, t->exe, t->args, t->dir );
    return n > 0 && (size_t)n < size && t->kind == hl_kind_of( t->appid );
}

static inline int hl_tile_parse( char *text, struct hl_tile *t )
{
    char *key, *value;
    unsigned long number;
    int got, seen = 0;
    memset( t, 0, sizeof(*t) );
    while ((got = hl_next_pair( &text, &key, &value )) > 0)
    {
        if (!strcmp( key, "version" ) && !(seen & 1))
        {
            if (!hl_unsigned( value, 1000, &number )) return HL_BAD_FORMAT;
            t->version = (unsigned)number; seen |= 1;
        }
        else if (!strcmp( key, "tile" ) && !(seen & 2))
        {
            if (!hl_value_ok( value, sizeof(t->tile) )) return HL_BAD_TILE;
            strcpy( t->tile, value ); seen |= 2;
        }
        else if (!strcmp( key, "appid" ) && !(seen & 4))
        {
            if (!hl_unsigned( value, 0xffffffffUL, &t->appid )) return HL_BAD_FORMAT;
            seen |= 4;
        }
        else if (!strcmp( key, "name" ) && !(seen & 8))
        {
            if (!hl_value_ok( value, sizeof(t->name) )) return HL_BAD_FORMAT;
            strcpy( t->name, value ); seen |= 8;
        }
        else if (!strcmp( key, "exe" ) && !(seen & 16))
        {
            if (!hl_windows_path_ok( value )) return HL_BAD_PATH;
            strcpy( t->exe, value ); seen |= 16;
        }
        else if (!strcmp( key, "args" ) && !(seen & 32))
        {
            if (!hl_value_ok( value, sizeof(t->args) )) return HL_BAD_FORMAT;
            strcpy( t->args, value ); seen |= 32;
        }
        else if (!strcmp( key, "dir" ) && !(seen & 64))
        {
            if (*value && !hl_windows_path_ok( value )) return HL_BAD_PATH;
            strcpy( t->dir, value ); seen |= 64;
        }
        else if (!strcmp( key, "kind" ) && !(seen & 128))
        {
            if (!strcmp( value, "nonsteam" )) t->kind = HL_KIND_NON_STEAM;
            else if (!strcmp( value, "steam" )) t->kind = HL_KIND_STEAM;
            else return HL_BAD_FORMAT;
            seen |= 128;
        }
        else return HL_BAD_FORMAT;
    }
    if (got < 0 || !(seen & 1) || !(seen & 2) || !(seen & 16)) return HL_BAD_FORMAT;
    if ((seen & 4) && t->kind != hl_kind_of( t->appid )) return HL_BAD_FORMAT;   /* the ID and its kind disagree */
    if (t->version != HL_TILE_VERSION) return HL_BAD_VERSION;
    if (!hl_tile_id_valid( t->tile )) return HL_BAD_TILE;
    return HL_OK;
}

/* Splits a command line as the Microsoft C runtime does (CommandLineToArgvW), as pw_hw_switch_program does for
 * next.txt (native/wine_hardware.c, W265): 2n backslashes and a quote give n backslashes and toggle quoting,
 * 2n+1 give n and a literal quote, "" inside quotes is a quote. Empty arguments are dropped, since next.txt has
 * no line for them. Returns how many, or -1 when one does not fit HL_PATH or there are more than HL_MAX_ARGS. */
static inline int hl_split_args( const char *at, char out[HL_MAX_ARGS][HL_PATH] )
{
    int count = 0;
    for (;;)
    {
        char word[HL_PATH];
        size_t n = 0;
        int quoted = 0, overflow = 0;
        while (*at == ' ' || *at == '\t') ++at;
        if (!*at) break;
        while (*at && (quoted || (*at != ' ' && *at != '\t')))
        {
            size_t slashes = 0;
            while (*at == '\\') { ++slashes; ++at; }
            if (*at == '"')
            {
                for (size_t i = 0; i < slashes / 2; i++) { if (n < sizeof(word) - 1) word[n++] = '\\'; else overflow = 1; }
                if (slashes % 2) { if (n < sizeof(word) - 1) word[n++] = '"'; else overflow = 1; ++at; }
                else if (quoted && at[1] == '"') { if (n < sizeof(word) - 1) word[n++] = '"'; else overflow = 1; at += 2; }
                else { quoted = !quoted; ++at; }
            }
            else
            {
                for (size_t i = 0; i < slashes; i++) { if (n < sizeof(word) - 1) word[n++] = '\\'; else overflow = 1; }
                if (*at && (quoted || (*at != ' ' && *at != '\t')))
                {
                    if (n < sizeof(word) - 1) word[n++] = *at; else overflow = 1;
                    ++at;
                }
            }
        }
        word[n] = 0;
        if (overflow) return -1;
        if (!n) continue;
        if (count >= HL_MAX_ARGS) return -1;
        memcpy( out[count++], word, n + 1 );
    }
    return count;
}

/* A non-Steam game's tile (05.27): PLAY starts its program through Explorer, a guest beside the desktop, and the
 * program as the title's own main one crashed (Need for Speed: Most Wanted, a page fault right after its WGL
 * context, twice) while it runs from PLAY and from the desktop. So the tile starts it as a Steam tile with a launcher
 * starts its game: C:\orbis\steam-open.exe --play <id> --wait is the main program, and it starts the launch plan
 * (Big Picture's format, native/steam/steam_bigpicture.inc.cpp RefreshLaunchPlan) with CreateProcessW, the way
 * Explorer starts a guest. The plan is written from the record at each claim (native/wine_hardware.c), so records
 * made before stay valid. */
#define HL_LAUNCHER "C:\\orbis\\steam-open.exe"
#define HL_LAUNCHER_DIR "C:\\orbis"
#define HL_PLAN_PARENT "/data/orbisdesk/steam"
#define HL_PLAN_DIR HL_PLAN_PARENT "/launch"   /* Z:\orbisdesk\steam\launch\<id>.plan, steam-open's PLAN_DIR */

/* the launch plan of a non-Steam tile: its program, command line ("program" args) and folder (the record's, or the
 * program's own); HL_OK or why not */
static inline int hl_plan_text( const struct hl_tile *t, char *out, size_t size )
{
    char dir[HL_PATH];
    const char *slash;
    int n;
    if (t->kind != HL_KIND_NON_STEAM || !t->exe[0]) return HL_BAD_FORMAT;
    if (t->dir[0]) snprintf( dir, sizeof(dir), "%s", t->dir );
    else
    {
        slash = strrchr( t->exe, '\\' );
        n = slash ? (int)(slash - t->exe) : 0;
        if (n == 2) n++;   /* "X:\" keeps its backslash */
        snprintf( dir, sizeof(dir), "%.*s", n, t->exe );
    }
    n = snprintf( out, size, "state=ok\nimage=%s\ncommand=\"%s\"%s%s\ndirectory=%s\nini=0\nchosen=0\n", t->exe, t->exe,
                  t->args[0] ? " " : "", t->args, dir );
    return n >= 0 && (size_t)n < size ? HL_OK : HL_BAD_FORMAT;
}

/* An Epic or GOG game's tile (2026-12-17): C:\orbis\steam-open.exe --store <id>, which hands the start to the
 * title's Steam client (native/steam/steam_shortcut.h WriteStoreShortcuts). Its ID is OrbisDesk's own (an Epic one
 * has the top bit, so its kind is nonsteam; a GOG one is under it), but it never has a launch plan: next.txt is the
 * record's command, with --wait, whatever the kind. */
static inline int hl_is_store( const struct hl_tile *t )
{
    size_t length = strlen( t->exe );
    return length >= 14 && !strcasecmp( t->exe + length - 14, "steam-open.exe" ) && !strncmp( t->args, "--store ", 8 );
}

/* the contents of next.txt (the EXE, then one argument per line) and next-context.txt (dir=, when there is one),
 * as pw_hw_switch_program writes them; HL_OK or why not */
static inline int hl_next_files( const struct hl_tile *t, char *next, size_t next_size, char *context, size_t context_size )
{
    char args[HL_MAX_ARGS][HL_PATH];
    int count = hl_split_args( t->args, args ), n;
    size_t used, length = strlen( t->exe );
    if (count < 0) return HL_TOO_MANY;
    if (t->kind == HL_KIND_NON_STEAM && !hl_is_store( t ))
    {
        n = snprintf( next, next_size, HL_LAUNCHER "\n--play\n%lu\n--wait\n", t->appid );
        if (n < 0 || (size_t)n >= next_size) return HL_BAD_FORMAT;
        n = snprintf( context, context_size, "dir=" HL_LAUNCHER_DIR "\n" );
        return n >= 0 && (size_t)n < context_size ? HL_OK : HL_BAD_FORMAT;
    }
    /* steam-open --play is the title's main program here, and the title ends with it: --wait keeps it until the
     * game it starts has gone (native/steam/orbis_steam_open.c) */
    if (length >= 14 && !strcasecmp( t->exe + length - 14, "steam-open.exe" ) && count >= 1 &&
        (!strcmp( args[0], "--play" ) || !strcmp( args[0], "--store" )))
    {
        int has = 0;
        for (int i = 1; i < count; i++) has |= !strcmp( args[i], "--wait" );
        if (!has)
        {
            if (count >= HL_MAX_ARGS) return HL_TOO_MANY;
            snprintf( args[count++], HL_PATH, "%s", "--wait" );
        }
    }
    n = snprintf( next, next_size, "%s\n", t->exe );
    if (n < 0 || (size_t)n >= next_size) return HL_BAD_FORMAT;
    used = (size_t)n;
    for (int i = 0; i < count; i++)
    {
        n = snprintf( next + used, next_size - used, "%s\n", args[i] );
        if (n < 0 || (size_t)n >= next_size - used) return HL_BAD_FORMAT;
        used += (size_t)n;
    }
    n = t->dir[0] ? snprintf( context, context_size, "dir=%s\n", t->dir ) : snprintf( context, context_size, "%s", "" );
    return n >= 0 && (size_t)n < context_size ? HL_OK : HL_BAD_FORMAT;
}

/* the session marker: which tile's game runs, and that leaving it goes back to PS4 Home */
static inline int hl_session_format( const char *tile, const char *request, char *out, size_t size )
{
    int n = snprintf( out, size, "tile=%s\nrequest=%s\nexit=home\n", tile, request );
    return n > 0 && (size_t)n < size;
}

/* the lowest slot in first..last whose ID taken() reports free; 0 when none is */
static inline unsigned hl_slot_pick_range( unsigned first, unsigned last, int (*taken)( const char *tile, void *context ),
                                           void *context )
{
    char id[10];
    for (unsigned slot = first ? first : 1; slot <= last; slot++)
        if (hl_tile_id( slot, id ) && !taken( id, context )) return slot;
    return 0;
}

/* Tile packages made on the console (native/home_link_pkg.c) take ORBL00005..ORBL00099: ORBL00001-4 were the
 * ready-made packages of builds up to 05.31, whose tiles may still be installed */
#define HL_GENERATED_FIRST 5u
#define HL_GENERATED_LAST 99u

/* a tile's picture: icon0.png, 512x512 */
#define HL_ICON_SIZE 512u

/* 1 when png starts like a PNG of width x height (signature and IHDR) */
static inline int hl_png_ok( const unsigned char *png, size_t size, unsigned width, unsigned height )
{
    static const unsigned char signature[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
#define HL_BE32( p ) ((unsigned long)(p)[0] << 24 | (unsigned long)(p)[1] << 16 | (unsigned long)(p)[2] << 8 | (p)[3])
    int ok = png && size >= 33 && !memcmp( png, signature, 8 ) && HL_BE32( png + 8 ) == 13 &&
             !memcmp( png + 12, "IHDR", 4 ) && HL_BE32( png + 16 ) == width && HL_BE32( png + 20 ) == height;
#undef HL_BE32
    return ok;
}

/* name cut to at most size-1 bytes at a UTF-8 character boundary (a package's TITLE: 127 bytes); 0 when empty */
static inline int hl_title_clip( const char *name, char *out, size_t size )
{
    size_t n;
    if (!name || !out || !size) return 0;
    n = strlen( name );
    if (n > size - 1) n = size - 1;
    while (n && ((unsigned char)name[n] & 0xc0) == 0x80) n--;   /* not inside a character */
    memcpy( out, name, n );
    out[n] = 0;
    return n != 0;
}

#endif
