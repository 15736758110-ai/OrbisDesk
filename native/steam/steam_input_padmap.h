/* SPDX-License-Identifier: MIT */
/* Issue 278: a Steam Input layout (a KeyValues "controller_mappings" file, as Steam saves and shares them) converted into
 * an OrbisDesk pad key map, C:\orbis\padmaps\<exe>.ini (native/hw_pad.c pw_hw_pad_profile: "source = key" lines,
 * "stick = mouse", "rstick = mouse").
 *
 * Only the plain part of a layout converts: the preset's groups attached to the face buttons, bumpers, Options/Share,
 * triggers, D-pad, both sticks and the touchpad click, each input's first key_press, mouse_button or mouse_wheel binding
 * of its Full_Press activator. Action layers, mode shifts, menus, chords, gyro, gamepad (xinput_button) and game action
 * bindings, and keys a padmap cannot name are counted as skipped. A layout with nothing convertible gives no padmap (its
 * game reads the pad itself; a padmap would turn the pad off for it).
 *
 * Header-only and portable (steam-open.exe, MinGW, and tests/test_steam_input_padmap_host.py): no Windows calls. */
#ifndef ORBISDESK_STEAM_INPUT_PADMAP_H
#define ORBISDESK_STEAM_INPUT_PADMAP_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SIP_MAX_BYTES (1024 * 1024)
#define SIP_MAX_NODES 16384
#define SIP_MAX_DEPTH 32

struct sip_node {
    const char *key, *value;  /* value NULL for a block */
    int child, next;          /* first child and next sibling, -1 for none */
};

struct sip_tree {
    char *text;  /* the tokens, each NUL-terminated (at most the input's size plus one byte a token) */
    struct sip_node *nodes;
    int count;
};

static int sip_lower(int c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; }

static int sip_same(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *b && sip_lower((unsigned char)*a) == sip_lower((unsigned char)*b)) a++, b++;
    return !*a && !*b;
}

/* the next token, copied NUL-terminated into *out: a quoted string (\" and \\ unescaped), '{', '}', or a bare word;
 * NULL at the end */
static char *sip_token(const char **at, char **out, int *brace)
{
    const char *p = *at;
    char *start = *out, *o = *out;
    *brace = 0;
    for (;;) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (p[0] == '/' && p[1] == '/') {
            while (*p && *p != '\n') p++;
            continue;
        }
        break;
    }
    if (!*p) {
        *at = p;
        return NULL;
    }
    if (*p == '{' || *p == '}') {
        *brace = *p;
        *o++ = *p++;
    } else if (*p == '"') {
        p++;
        while (*p && *p != '"') {
            if (*p == '\\' && (p[1] == '"' || p[1] == '\\')) p++;
            *o++ = *p++;
        }
        if (*p == '"') p++;
    } else
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && *p != '{' && *p != '}' && *p != '"')
            *o++ = *p++;
    *o++ = 0;
    *out = o;
    *at = p;
    return start;
}

static int sip_add(struct sip_tree *tree, const char *key, const char *value)
{
    if (tree->count >= SIP_MAX_NODES) return -1;
    struct sip_node *node = &tree->nodes[tree->count];
    node->key = key;
    node->value = value;
    node->child = node->next = -1;
    return tree->count++;
}

/* reads "key value" and "key { ... }" pairs into the block `parent` (-1: the top level) up to its closing brace */
static int sip_block(struct sip_tree *tree, const char **at, char **out, int parent, int depth)
{
    int last = -1, brace;
    if (depth > SIP_MAX_DEPTH) return 0;
    for (;;) {
        char *key = sip_token(at, out, &brace);
        if (!key) return parent < 0;    /* the end: fine only at the top level */
        if (brace == '}') return parent >= 0;
        if (brace) return 0;            /* a block without a key */
        char *value = sip_token(at, out, &brace);
        if (!value || brace == '}') return 0;
        int node = sip_add(tree, key, brace ? NULL : value);
        if (node < 0) return 0;
        if (last < 0) {
            if (parent >= 0) tree->nodes[parent].child = node;
        } else tree->nodes[last].next = node;
        last = node;
        if (brace == '{' && !sip_block(tree, at, out, node, depth + 1)) return 0;
        if (!brace) {
            /* a conditional after a value ([$WIN32]) */
            const char *after = *at;
            while (*after == ' ' || *after == '\t') after++;
            if (*after == '[') {
                while (*after && *after != ']' && *after != '\n') after++;
                if (*after == ']') after++;
                *at = after;
            }
        }
    }
}

static void sip_free(struct sip_tree *tree)
{
    free(tree->text);
    free(tree->nodes);
    tree->text = NULL;
    tree->nodes = NULL;
    tree->count = 0;
}

/* 1 on success; the top-level nodes start at index 0 and follow `next` */
static int sip_parse(struct sip_tree *tree, const char *data, size_t size)
{
    memset(tree, 0, sizeof(*tree));
    if (size > SIP_MAX_BYTES) return 0;
    tree->text = (char *)malloc(size * 2 + 2);  /* a token per input byte at worst: its byte and a NUL */
    tree->nodes = (struct sip_node *)malloc(sizeof(struct sip_node) * SIP_MAX_NODES);
    if (!tree->text || !tree->nodes) {
        sip_free(tree);
        return 0;
    }
    char *source = (char *)malloc(size + 1), *out = tree->text;
    if (!source) {
        sip_free(tree);
        return 0;
    }
    memcpy(source, data, size);
    source[size] = 0;  /* a NUL inside the file ends it */
    const char *at = source;
    if (size >= 3 && (unsigned char)at[0] == 0xef && (unsigned char)at[1] == 0xbb && (unsigned char)at[2] == 0xbf) at += 3;
    const int parsed = sip_block(tree, &at, &out, -1, 0);
    free(source);
    if (!parsed || !tree->count) {
        sip_free(tree);
        return 0;
    }
    return 1;
}

static int sip_find(const struct sip_tree *tree, int first, const char *key)
{
    for (int node = first; node >= 0; node = tree->nodes[node].next)
        if (sip_same(tree->nodes[node].key, key)) return node;
    return -1;
}

static const char *sip_value(const struct sip_tree *tree, int block, const char *key)
{
    if (block < 0) return NULL;
    int node = sip_find(tree, tree->nodes[block].child, key);
    return node >= 0 ? tree->nodes[node].value : NULL;
}

/* Steam Input's key names (key_press) as a padmap names them (native/hw_pad.c profile_vk); NULL when it can't */
static const char *sip_padmap_key(const char *steam, char *letter)
{
    static const char *const names[][2] = {
        {"SPACE", "space"}, {"RETURN", "enter"}, {"ENTER", "enter"}, {"ESCAPE", "escape"}, {"TAB", "tab"},
        {"BACKSPACE", "backspace"}, {"LEFT_SHIFT", "lshift"}, {"RIGHT_SHIFT", "rshift"}, {"SHIFT", "shift"},
        {"LEFT_CONTROL", "lctrl"}, {"RIGHT_CONTROL", "rctrl"}, {"CONTROL", "ctrl"}, {"LEFT_ALT", "lalt"},
        {"RIGHT_ALT", "ralt"}, {"ALT", "alt"}, {"UP_ARROW", "up"}, {"DOWN_ARROW", "down"}, {"LEFT_ARROW", "left"},
        {"RIGHT_ARROW", "right"}, {"HOME", "home"}, {"END", "end"}, {"PAGE_UP", "pageup"}, {"PAGE_DOWN", "pagedown"},
        {"INSERT", "insert"}, {"DELETE", "delete"}, {"COMMA", "comma"}, {"PERIOD", "period"},
        {"LEFT_BRACKET", "bracket_left"}, {"RIGHT_BRACKET", "bracket_right"}, {"SEMICOLON", "semicolon"},
        {"SINGLE_QUOTE", "quote"}, {"APOSTROPHE", "quote"}, {"FORWARD_SLASH", "slash"}, {"SLASH", "slash"},
        {"BACKSLASH", "backslash"}, {"BACK_SLASH", "backslash"}, {"DASH", "minus"}, {"MINUS", "minus"},
        {"EQUALS", "equals"}, {"BACK_TICK", "grave"}, {"BACKTICK", "grave"}, {"GRAVE", "grave"},
        {"CAPSLOCK", "capslock"}, {"CAPS_LOCK", "capslock"}};
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (sip_same(steam, names[i][0])) return names[i][1];
    if (steam[0] && !steam[1] && ((steam[0] >= 'A' && steam[0] <= 'Z') || (steam[0] >= 'a' && steam[0] <= 'z') ||
                                  (steam[0] >= '0' && steam[0] <= '9'))) {
        letter[0] = (char)sip_lower((unsigned char)steam[0]);
        letter[1] = 0;
        return letter;
    }
    if ((steam[0] == 'F' || steam[0] == 'f') && steam[1] >= '1' && steam[1] <= '9') {
        int n = atoi(steam + 1);
        if (n >= 1 && n <= 12) {
            snprintf(letter, 4, "f%d", n);
            return letter;
        }
    }
    return NULL;
}

/* the padmap key of one binding text ("key_press W, Forward, "), NULL when it is none */
static const char *sip_binding_key(const char *binding, char *buffer)
{
    char kind[24] = {0}, name[24] = {0};
    if (sscanf(binding, " %23[a-z_] %23[A-Za-z0-9_]", kind, name) != 2) return NULL;
    if (!strcmp(kind, "key_press")) return sip_padmap_key(name, buffer);
    if (!strcmp(kind, "mouse_button")) {
        if (sip_same(name, "LEFT")) return "mouse_left";
        if (sip_same(name, "RIGHT")) return "mouse_right";
        if (sip_same(name, "MIDDLE")) return "mouse_middle";
        return NULL;
    }
    if (!strcmp(kind, "mouse_wheel")) {
        if (sip_same(name, "SCROLL_UP")) return "wheel_up";
        if (sip_same(name, "SCROLL_DOWN")) return "wheel_down";
    }
    return NULL;
}

/* the padmap key of a group input: its Full_Press activator's first convertible binding (any activator without one) */
static const char *sip_input_key(const struct sip_tree *tree, int input, char *buffer, int *bindings)
{
    int activators = input >= 0 ? sip_find(tree, tree->nodes[input].child, "activators") : -1;
    *bindings = 0;
    if (activators < 0) return NULL;
    int first = tree->nodes[activators].child, order[2] = {sip_find(tree, first, "Full_Press"), first};
    for (int pass = 0; pass < 2; pass++)
        for (int activator = order[pass]; activator >= 0; activator = pass ? tree->nodes[activator].next : -1) {
            int set = sip_find(tree, tree->nodes[activator].child, "bindings");
            for (int binding = set >= 0 ? tree->nodes[set].child : -1; binding >= 0; binding = tree->nodes[binding].next)
                if (sip_same(tree->nodes[binding].key, "binding") && tree->nodes[binding].value) {
                    ++*bindings;
                    const char *key = sip_binding_key(tree->nodes[binding].value, buffer);
                    if (key) return key;
                }
            if (!pass && *bindings) return NULL;  /* Full_Press bound to something a padmap can't hold */
        }
    return NULL;
}

struct sip_result {
    char title[96];
    int mapped, skipped;
};

struct sip_out {
    char *text;
    size_t size, used;
    char sources[32][16];
    int count;
};

static int sip_emit(struct sip_out *out, const char *source, const char *key)
{
    for (int i = 0; i < out->count; i++)
        if (!strcmp(out->sources[i], source)) return 0;  /* the first binding of a source wins */
    if (out->count >= 32) return 0;
    int n = snprintf(out->text + out->used, out->size - out->used, "%s = %s\n", source, key);
    if (n < 0 || (size_t)n >= out->size - out->used) return 0;
    out->used += (size_t)n;
    snprintf(out->sources[out->count++], sizeof(out->sources[0]), "%s", source);
    return 1;
}

/* the inputs of one group, attached to `source` in the preset */
static void sip_group(const struct sip_tree *tree, int group, const char *source, struct sip_out *out,
                      struct sip_result *result)
{
    static const char *const face[][2] = {{"button_a", "cross"}, {"button_b", "circle"}, {"button_x", "square"},
                                          {"button_y", "triangle"}};
    static const char *const switches[][2] = {{"left_bumper", "l1"}, {"right_bumper", "r1"},
                                              {"button_escape", "options"}, {"button_menu", "touchpad"}};
    static const char *const dirs[] = {"dpad_north", "dpad_south", "dpad_west", "dpad_east"};
    static const char *const pad[] = {"up", "down", "left", "right"};
    static const char *const stick[] = {"stick_up", "stick_down", "stick_left", "stick_right"};
    static const char *const rstick[] = {"rstick_up", "rstick_down", "rstick_left", "rstick_right"};
    static const char *const mouse_modes[] = {"joystick_mouse", "absolute_mouse", "mouse_joystick", "joystick_camera",
                                              "mouse_region", "flickstick"};
    const char *mode = sip_value(tree, group, "mode");
    int inputs = sip_find(tree, tree->nodes[group].child, "inputs"), bindings;
    char buffer[8];
    const char *key;
    if (!mode) mode = "";
#define SIP_INPUT(name) (inputs >= 0 ? sip_find(tree, tree->nodes[inputs].child, (name)) : -1)
#define SIP_MAP(name, target)                                                                              \
    do {                                                                                                   \
        int sip_in = SIP_INPUT(name);                                                                      \
        if (sip_in < 0) break;                                                                             \
        key = sip_input_key(tree, sip_in, buffer, &bindings);                                              \
        if (key && sip_emit(out, (target), key)) result->mapped++;                                         \
        else if (bindings) result->skipped++;                                                              \
    } while (0)
    if (sip_same(source, "button_diamond")) {
        for (int i = 0; i < 4; i++) SIP_MAP(face[i][0], face[i][1]);
    } else if (sip_same(source, "switch")) {
        for (int i = 0; i < 4; i++) SIP_MAP(switches[i][0], switches[i][1]);
    } else if (sip_same(source, "left_trigger") || sip_same(source, "right_trigger")) {
        const char *target = sip_same(source, "left_trigger") ? "l2" : "r2";
        SIP_MAP("click", target);
        SIP_MAP("edge", target);
    } else if (sip_same(source, "dpad") || sip_same(source, "joystick") || sip_same(source, "right_joystick")) {
        const char *const *targets = sip_same(source, "dpad") ? pad : sip_same(source, "joystick") ? stick : rstick;
        int mouse = 0;
        for (unsigned i = 0; i < sizeof(mouse_modes) / sizeof(mouse_modes[0]); i++)
            if (sip_same(mode, mouse_modes[i])) mouse = 1;
        if (sip_same(mode, "dpad") || sip_same(mode, "four_buttons")) {
            for (int i = 0; i < 4; i++) SIP_MAP(dirs[i], targets[i]);
        } else if (mouse && !sip_same(source, "dpad")) {
            if (sip_emit(out, sip_same(source, "joystick") ? "stick" : "rstick", "mouse")) result->mapped++;
        } else if (!sip_same(mode, "joystick_move") || inputs >= 0)
            result->skipped++;
        if (!sip_same(source, "dpad")) SIP_MAP("click", sip_same(source, "joystick") ? "l3" : "r3");
    } else if (sip_same(source, "center_trackpad") || sip_same(source, "right_trackpad")) {
        SIP_MAP("click", "touchpad");
    } else if (inputs >= 0)
        result->skipped++;  /* gyro, left_trackpad and the rest */
#undef SIP_MAP
#undef SIP_INPUT
}

/* Converts a layout to padmap text in `text` (a comment line naming the layout, then "source = key" lines).
 * Returns the number of mappings; 0 when there is nothing to write (no layout, nothing convertible). */
static int sip_convert(const char *data, size_t size, char *text, size_t text_size, struct sip_result *result)
{
    struct sip_tree tree;
    memset(result, 0, sizeof(*result));
    if (text_size) text[0] = 0;
    if (!sip_parse(&tree, data, size)) return 0;
    int mappings = sip_find(&tree, 0, "controller_mappings");
    if (mappings < 0 || tree.nodes[mappings].value) {
        sip_free(&tree);
        return 0;
    }
    const char *title = sip_value(&tree, mappings, "title");
    if (title && title[0] == '#') {  /* Steam's templates: a token, the English title under localization */
        int local = sip_find(&tree, tree.nodes[mappings].child, "localization");
        int english = local >= 0 ? sip_find(&tree, tree.nodes[local].child, "english") : -1;
        const char *named = sip_value(&tree, english, "title");
        if (named) title = named;
    }
    snprintf(result->title, sizeof(result->title), "%s", title ? title : "");
    for (char *c = result->title; *c; c++)
        if (*c == '\n' || *c == '\r') *c = ' ';
    /* the preset: id 0, else the first */
    int first = tree.nodes[mappings].child, preset = -1;
    for (int node = first; node >= 0; node = tree.nodes[node].next)
        if (sip_same(tree.nodes[node].key, "preset") && !tree.nodes[node].value) {
            const char *id = sip_value(&tree, node, "id");
            if (preset < 0 || (id && !strcmp(id, "0"))) preset = node;
            if (id && !strcmp(id, "0")) break;
        }
    struct sip_out out = {text, text_size, 0, {{0}}, 0};
    int header = snprintf(text, text_size, "; Steam Input layout \"%s\" (issue 278)\n", result->title);
    if (header < 0 || (size_t)header >= text_size) {
        sip_free(&tree);
        return 0;
    }
    out.used = (size_t)header;
    int sources = preset >= 0 ? sip_find(&tree, tree.nodes[preset].child, "group_source_bindings") : -1;
    for (int bind = sources >= 0 ? tree.nodes[sources].child : -1; bind >= 0; bind = tree.nodes[bind].next) {
        const char *how = tree.nodes[bind].value;
        char source[40] = {0}, state[24] = {0}, shift[24] = {0};
        if (!how || sscanf(how, " %39s %23s %23s", source, state, shift) < 2 || !sip_same(state, "active") || shift[0])
            continue;  /* inactive, and mode shifts */
        for (int group = first; group >= 0; group = tree.nodes[group].next)
            if (sip_same(tree.nodes[group].key, "group") && !tree.nodes[group].value) {
                const char *id = sip_value(&tree, group, "id");
                if (id && !strcmp(id, tree.nodes[bind].key)) {
                    sip_group(&tree, group, source, &out, result);
                    break;
                }
            }
    }
    sip_free(&tree);
    if (!result->mapped) text[0] = 0;
    return result->mapped;
}

#endif
