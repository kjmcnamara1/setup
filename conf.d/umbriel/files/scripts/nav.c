/* Directional focus/move for Mod+hjkl / Mod+Shift+hjkl over UMBRIEL_SOCKET.
 * Build: cc -O2 -Wall -Wextra -o nav nav.c -lm
 */
#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define STEP 30

typedef enum { DIR_LEFT, DIR_RIGHT, DIR_UP, DIR_DOWN } Dir;
typedef struct { int x, y, w, h; } Rect;

typedef struct {
    char *id;
    char *output;
    char *workspace;
    char *scratchpad;
    Rect r;
    int column;
    int row;
    int tab_index;
    bool floating;
    bool tabbed;
    bool visible;
    bool minimized;
    bool active;
    bool focused;
} Window;

typedef struct {
    char *name;
    char *active_workspace;
    Rect whole;
    Rect usable;
    bool focused;
} Output;

static bool g_dry_run = false;
static const char *g_sock_path = NULL;
static const char *g_launch_token = NULL;

static const char *dir_name(Dir d) {
    static const char *names[] = {"left", "right", "up", "down"};
    return names[d];
}

static bool parse_dir(const char *s, Dir *out) {
    if (strcmp(s, "left") == 0) { *out = DIR_LEFT; return true; }
    if (strcmp(s, "right") == 0) { *out = DIR_RIGHT; return true; }
    if (strcmp(s, "up") == 0) { *out = DIR_UP; return true; }
    if (strcmp(s, "down") == 0) { *out = DIR_DOWN; return true; }
    return false;
}

static int rect_pos(Rect r, bool is_y) { return is_y ? r.y : r.x; }
static int rect_size(Rect r, bool is_y) { return is_y ? r.h : r.w; }

/* --- Minimal JSON parser --- */

typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } JType;

typedef struct JVal JVal;
typedef struct { char *key; JVal *val; } JKV;

struct JVal {
    JType type;
    union {
        bool b;
        double n;
        char *s;
        struct { JVal **items; size_t len; } arr;
        struct { JKV *items; size_t len; } obj;
    } u;
};

static const char *skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    return p;
}

static char *parse_jstr(const char **pp) {
    const char *p = *pp;
    if (*p != '"') return NULL;
    p++;
    size_t cap = 32, len = 0;
    char *buf = malloc(cap);
    while (*p && *p != '"') {
        unsigned char c = (unsigned char)*p++;
        if (c == '\\') {
            char e = *p++;
            if (!e) break;
            switch (e) {
            case '"': case '\\': case '/': c = (unsigned char)e; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            case 'u': {
                unsigned int cp = 0;
                for (int i = 0; i < 4 && isxdigit((unsigned char)*p); i++, p++) {
                    cp <<= 4;
                    if (*p >= '0' && *p <= '9') cp |= (unsigned int)(*p - '0');
                    else if (*p >= 'a' && *p <= 'f') cp |= (unsigned int)(*p - 'a' + 10);
                    else cp |= (unsigned int)(*p - 'A' + 10);
                }
                if (len + 4 >= cap) { cap *= 2; buf = realloc(buf, cap); }
                if (cp < 0x80) {
                    buf[len++] = (char)cp;
                } else if (cp < 0x800) {
                    buf[len++] = (char)(0xC0 | (cp >> 6));
                    buf[len++] = (char)(0x80 | (cp & 0x3F));
                } else {
                    buf[len++] = (char)(0xE0 | (cp >> 12));
                    buf[len++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                    buf[len++] = (char)(0x80 | (cp & 0x3F));
                }
                continue;
            }
            default: c = (unsigned char)e; break;
            }
        }
        if (len + 2 >= cap) { cap *= 2; buf = realloc(buf, cap); }
        buf[len++] = (char)c;
    }
    if (*p == '"') p++;
    buf[len] = '\0';
    *pp = p;
    return buf;
}

static JVal *parse_jval(const char **pp);

static JVal *parse_jval(const char **pp) {
    const char *p = skip_ws(*pp);
    JVal *v = calloc(1, sizeof(JVal));
    if (*p == '"') {
        v->type = J_STR;
        v->u.s = parse_jstr(&p);
    } else if (*p == '{') {
        v->type = J_OBJ;
        p = skip_ws(p + 1);
        size_t cap = 0;
        while (*p && *p != '}') {
            char *k = parse_jstr(&p);
            p = skip_ws(p);
            if (*p == ':') p++;
            JVal *val = parse_jval(&p);
            if (v->u.obj.len == cap) {
                cap = cap ? cap * 2 : 8;
                v->u.obj.items = realloc(v->u.obj.items, cap * sizeof(JKV));
            }
            v->u.obj.items[v->u.obj.len++] = (JKV){k, val};
            p = skip_ws(p);
            if (*p == ',') p = skip_ws(p + 1);
        }
        if (*p == '}') p++;
    } else if (*p == '[') {
        v->type = J_ARR;
        p = skip_ws(p + 1);
        size_t cap = 0;
        while (*p && *p != ']') {
            JVal *item = parse_jval(&p);
            if (v->u.arr.len == cap) {
                cap = cap ? cap * 2 : 8;
                v->u.arr.items = realloc(v->u.arr.items, cap * sizeof(JVal *));
            }
            v->u.arr.items[v->u.arr.len++] = item;
            p = skip_ws(p);
            if (*p == ',') p = skip_ws(p + 1);
        }
        if (*p == ']') p++;
    } else if (strncmp(p, "true", 4) == 0) {
        v->type = J_BOOL; v->u.b = true; p += 4;
    } else if (strncmp(p, "false", 5) == 0) {
        v->type = J_BOOL; v->u.b = false; p += 5;
    } else if (strncmp(p, "null", 4) == 0) {
        v->type = J_NULL; p += 4;
    } else if (*p == '-' || isdigit((unsigned char)*p)) {
        v->type = J_NUM;
        char *end = NULL;
        v->u.n = strtod(p, &end);
        p = end;
    } else {
        free(v);
        return NULL;
    }
    *pp = p;
    return v;
}

static void free_jval(JVal *v) {
    if (!v) return;
    if (v->type == J_STR) free(v->u.s);
    else if (v->type == J_ARR) {
        for (size_t i = 0; i < v->u.arr.len; i++) free_jval(v->u.arr.items[i]);
        free(v->u.arr.items);
    } else if (v->type == J_OBJ) {
        for (size_t i = 0; i < v->u.obj.len; i++) {
            free(v->u.obj.items[i].key);
            free_jval(v->u.obj.items[i].val);
        }
        free(v->u.obj.items);
    }
    free(v);
}

static JVal *jobj_get(const JVal *o, const char *key) {
    if (!o || o->type != J_OBJ) return NULL;
    for (size_t i = 0; i < o->u.obj.len; i++) {
        if (strcmp(o->u.obj.items[i].key, key) == 0) return o->u.obj.items[i].val;
    }
    return NULL;
}

static const char *jstr(const JVal *o, const char *key) {
    JVal *v = jobj_get(o, key);
    return (v && v->type == J_STR) ? v->u.s : "";
}

static int jint(const JVal *o, const char *key, int def) {
    JVal *v = jobj_get(o, key);
    return (v && v->type == J_NUM) ? (int)v->u.n : def;
}

static bool jbool(const JVal *o, const char *key) {
    JVal *v = jobj_get(o, key);
    return (v && v->type == J_BOOL) ? v->u.b : false;
}

/* --- Umbriel IPC --- */

static const char *get_socket_path(void) {
    if (g_sock_path) return g_sock_path;
    const char *env = getenv("UMBRIEL_SOCKET");
    if (env && *env) {
        g_sock_path = env;
        return g_sock_path;
    }
    static char fallback[256];
    const char *xdg = getenv("XDG_RUNTIME_DIR");
    const char *disp = getenv("WAYLAND_DISPLAY");
    if (xdg && *xdg) {
        snprintf(fallback, sizeof(fallback), "%s/umbriel-%s.sock", xdg, (disp && *disp) ? disp : "wayland-0");
        g_sock_path = fallback;
    }
    return g_sock_path;
}

static JVal *ipc_call(const char *json_req) {
    const char *path = get_socket_path();
    if (!path) return NULL;

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return NULL;

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(addr.sun_path)) { close(fd); return NULL; }
    strcpy(addr.sun_path, path);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return NULL;
    }

    size_t req_len = strlen(json_req);
    size_t sent = 0;
    while (sent < req_len) {
        ssize_t n = write(fd, json_req + sent, req_len - sent);
        if (n <= 0) { close(fd); return NULL; }
        sent += (size_t)n;
    }

    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    for (;;) {
        if (len + 4096 > cap) { cap *= 2; buf = realloc(buf, cap); }
        ssize_t n = read(fd, buf + len, cap - len - 1);
        if (n <= 0) break;
        len += (size_t)n;
        if (memchr(buf + len - n, '\n', (size_t)n)) break;
    }
    close(fd);
    buf[len] = '\0';

    const char *p = buf;
    JVal *resp = parse_jval(&p);
    free(buf);
    return resp;
}

static void json_escape_into(FILE *f, const char *s) {
    fputc('"', f);
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') { fputc('\\', f); fputc(*s, f); }
        else fputc(*s, f);
    }
    fputc('"', f);
}

static int send_action(const char *action, const char *window_id,
                       bool has_delta, int dx, int dy,
                       bool has_move_to, int mx, int my) {
    if (g_dry_run) {
        if (has_delta) {
            printf("%s %d %d --window %s\n", action, dx, dy, window_id);
        } else if (has_move_to) {
            printf("%s top_left %d %d --window %s\n", action, mx, my, window_id);
        } else if (window_id) {
            printf("%s %s\n", action, window_id);
        } else {
            printf("%s\n", action);
        }
        return 0;
    }

    char *req = NULL;
    size_t rlen = 0;
    FILE *f = open_memstream(&req, &rlen);
    fprintf(f, "{\"cmd\":\"action\",\"action\":");
    json_escape_into(f, action);
    if (g_launch_token && *g_launch_token) {
        fprintf(f, ",\"launch_token\":");
        json_escape_into(f, g_launch_token);
    }
    if (window_id) {
        fprintf(f, ",\"window\":");
        json_escape_into(f, window_id);
    }
    if (has_delta) fprintf(f, ",\"dx\":%d,\"dy\":%d", dx, dy);
    if (has_move_to) fprintf(f, ",\"anchor\":\"top_left\",\"x\":%d,\"y\":%d", mx, my);
    fprintf(f, "}\n");
    fclose(f);

    JVal *resp = ipc_call(req);
    free(req);
    int rc = (resp && jobj_get(resp, "ok") != NULL) ? 0 : 1;
    free_jval(resp);
    return rc;
}

static int msg_simple(const char *action) {
    return send_action(action, NULL, false, 0, 0, false, 0, 0);
}

static int msg_fmt(const char *prefix, Dir d) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%s%s", prefix, dir_name(d));
    return msg_simple(buf);
}

static int config_int(const char *key, int def) {
    char req[256];
    snprintf(req, sizeof(req), "{\"cmd\":\"config-get\",\"args\":[\"%s\"]}\n", key);
    JVal *resp = ipc_call(req);
    int val = def;
    if (resp) {
        JVal *ok = jobj_get(resp, "ok");
        if (ok) val = jint(ok, "value", def);
        free_jval(resp);
    }
    return val;
}

/* --- Data loading --- */

static Window *query_windows(size_t *out_len, JVal **keep_json) {
    *out_len = 0;
    *keep_json = ipc_call("{\"cmd\":\"windows\"}\n");
    if (!*keep_json) return NULL;
    JVal *ok = jobj_get(*keep_json, "ok");
    if (!ok || ok->type != J_ARR || ok->u.arr.len == 0) return NULL;

    size_t n = ok->u.arr.len;
    Window *wins = calloc(n, sizeof(Window));
    for (size_t i = 0; i < n; i++) {
        JVal *w = ok->u.arr.items[i];
        wins[i].id = (char *)jstr(w, "id");
        wins[i].output = (char *)jstr(w, "output");
        wins[i].workspace = (char *)jstr(w, "workspace");
        wins[i].scratchpad = (char *)jstr(w, "scratchpad");
        wins[i].r = (Rect){jint(w, "x", 0), jint(w, "y", 0), jint(w, "w", 0), jint(w, "h", 0)};
        wins[i].column = jint(w, "column", 0);
        wins[i].row = jint(w, "row", 0);
        wins[i].tab_index = jint(w, "tab_index", 0);
        wins[i].floating = jbool(w, "floating");
        wins[i].tabbed = jbool(w, "tabbed");
        wins[i].visible = jbool(w, "visible");
        wins[i].minimized = jbool(w, "minimized");
        wins[i].active = jbool(w, "active");
        wins[i].focused = jbool(w, "focused");
    }
    *out_len = n;
    return wins;
}

static Output *query_outputs(size_t *out_len, JVal **keep_json) {
    *out_len = 0;
    *keep_json = ipc_call("{\"cmd\":\"outputs\"}\n");
    if (!*keep_json) return NULL;
    JVal *ok = jobj_get(*keep_json, "ok");
    if (!ok || ok->type != J_ARR || ok->u.arr.len == 0) return NULL;

    size_t n = ok->u.arr.len;
    Output *outs = calloc(n, sizeof(Output));
    for (size_t i = 0; i < n; i++) {
        JVal *o = ok->u.arr.items[i];
        outs[i].name = (char *)jstr(o, "name");
        outs[i].active_workspace = (char *)jstr(o, "active_workspace");
        outs[i].focused = jbool(o, "focused");
        JVal *pos = jobj_get(o, "position");
        JVal *ls = jobj_get(o, "logical_size");
        JVal *ua = jobj_get(o, "usable_area");
        outs[i].whole = (Rect){
            jint(pos, "x", 0), jint(pos, "y", 0),
            jint(ls, "width", 0), jint(ls, "height", 0)
        };
        outs[i].usable = (Rect){
            jint(ua, "x", 0), jint(ua, "y", 0),
            jint(ua, "width", 0), jint(ua, "height", 0)
        };
    }
    *out_len = n;
    return outs;
}

/* --- Navigation logic --- */

static bool same_column(const Window *w, const Window *a) {
    return !w->floating
        && strcmp(w->output, a->output) == 0
        && strcmp(w->workspace, a->workspace) == 0
        && strcmp(w->scratchpad, a->scratchpad) == 0
        && w->column == a->column;
}

static int cmp_win_row(const void *pa, const void *pb) {
    const Window *a = *(const Window *const *)pa;
    const Window *b = *(const Window *const *)pb;
    return (a->row > b->row) - (a->row < b->row);
}

static void group_tabs(const Window *wins, size_t nwins, const Window *a,
                       int *out_min, int *out_max, size_t *out_count) {
    *out_min = 0;
    *out_max = 0;
    *out_count = 0;
    const Window **col = malloc(nwins * sizeof(Window *));
    size_t ncol = 0;
    for (size_t i = 0; i < nwins; i++) {
        if (same_column(&wins[i], a)) col[ncol++] = &wins[i];
    }
    qsort(col, ncol, sizeof(Window *), cmp_win_row);

    size_t g_start = 0, g_end = 0;
    bool prev_tabbed = false;
    bool found = false;
    for (size_t i = 0; i < ncol; i++) {
        if (col[i]->tabbed && prev_tabbed && col[i]->tab_index > 0) {
            g_end = i + 1;
        } else if (col[i]->tabbed) {
            for (size_t j = g_start; j < g_end; j++) {
                if (strcmp(col[j]->id, a->id) == 0) { found = true; break; }
            }
            if (found) break;
            g_start = i;
            g_end = i + 1;
        }
        prev_tabbed = col[i]->tabbed;
    }
    if (!found) {
        for (size_t j = g_start; j < g_end; j++) {
            if (strcmp(col[j]->id, a->id) == 0) { found = true; break; }
        }
    }
    if (found && g_end > g_start) {
        int mn = col[g_start]->tab_index, mx = mn;
        for (size_t j = g_start + 1; j < g_end; j++) {
            int t = col[j]->tab_index;
            if (t < mn) mn = t;
            if (t > mx) mx = t;
        }
        *out_min = mn;
        *out_max = mx;
        *out_count = g_end - g_start;
    }
    free(col);
}

static bool is_other(const Window *w, const Window *a, bool floating_only) {
    return strcmp(w->id, a->id) != 0
        && w->visible
        && !w->minimized
        && strcmp(w->output, a->output) == 0
        && (w->floating || !floating_only);
}

static int do_focus(Dir d, const Window *wins, size_t nwins, const Window *a) {
    if (!a) return msg_fmt("window-focus-or-output-", d);

    if (a->floating) {
        bool is_y = (d == DIR_UP || d == DIR_DOWN);
        int sign = (d == DIR_RIGHT || d == DIR_DOWN) ? 1 : -1;
        bool p_is_y = !is_y;

        double ac = rect_pos(a->r, is_y) + rect_size(a->r, is_y) / 2.0;
        double apc = rect_pos(a->r, p_is_y) + rect_size(a->r, p_is_y) / 2.0;
        int alo = rect_pos(a->r, p_is_y);
        int ahi = alo + rect_size(a->r, p_is_y);

        const char *best_id = NULL;
        bool best_no_ov = true;
        double best_dist = 0.0;

        for (size_t i = 0; i < nwins; i++) {
            const Window *w = &wins[i];
            if (!is_other(w, a, true)) continue;
            double wc = rect_pos(w->r, is_y) + rect_size(w->r, is_y) / 2.0;
            double primary = (wc - ac) * sign;
            if (primary <= 0.0) continue;

            int wlo = rect_pos(w->r, p_is_y);
            int whi = wlo + rect_size(w->r, p_is_y);
            bool no_ov = !(wlo < ahi && whi > alo);
            double wpc = rect_pos(w->r, p_is_y) + rect_size(w->r, p_is_y) / 2.0;
            double dist = primary + 2.0 * fabs(wpc - apc);

            if (!best_id || (no_ov < best_no_ov) || (no_ov == best_no_ov && dist < best_dist)) {
                best_id = w->id;
                best_no_ov = no_ov;
                best_dist = dist;
            }
        }
        if (best_id) return send_action("window-focus", best_id, false, 0, 0, false, 0, 0);
        return msg_fmt("output-focus-", d);
    }

    if ((d == DIR_UP || d == DIR_DOWN) && a->tabbed) {
        int mn, mx;
        size_t cnt;
        group_tabs(wins, nwins, a, &mn, &mx, &cnt);
        if (d == DIR_DOWN && a->tab_index < mx) return msg_simple("column-focus-tab-next");
        if (d == DIR_UP && a->tab_index > mn) return msg_simple("column-focus-tab-previous");
    }
    return msg_fmt("window-focus-or-output-", d);
}

static const Output *neighbour_output(const Output *outs, size_t nouts, Rect cur, Dir d) {
    bool is_y = (d == DIR_UP || d == DIR_DOWN);
    int sign = (d == DIR_RIGHT || d == DIR_DOWN) ? 1 : -1;
    bool p_is_y = !is_y;

    int lo = rect_pos(cur, p_is_y);
    int hi = lo + rect_size(cur, p_is_y);
    int edge = rect_pos(cur, is_y) + (sign > 0 ? rect_size(cur, is_y) : 0);

    const Output *best = NULL;
    int best_dist = 0;
    for (size_t i = 0; i < nouts; i++) {
        Rect r = outs[i].whole;
        int olo = rect_pos(r, p_is_y);
        int ohi = olo + rect_size(r, p_is_y);
        if (!(olo < hi && ohi > lo)) continue;
        int near = rect_pos(r, is_y) + (sign > 0 ? 0 : rect_size(r, is_y));
        int dist = (near - edge) * sign;
        if (dist >= 0 && (!best || dist < best_dist)) {
            best = &outs[i];
            best_dist = dist;
        }
    }
    return best;
}

static int move_floating(Dir d, const Window *wins, size_t nwins, const Window *a,
                         const Output *outs, size_t nouts) {
    bool is_y = (d == DIR_UP || d == DIR_DOWN);
    int sign = (d == DIR_RIGHT || d == DIR_DOWN) ? 1 : -1;
    bool p_is_y = !is_y;

    int gap = config_int("layout.gap", 16);
    int border = config_int("appearance.border_width", 0);
    int pad = gap + 2 * border;
    int inset = gap + border;

    const Output *out = NULL;
    for (size_t i = 0; i < nouts; i++) {
        if (strcmp(outs[i].name, a->output) == 0) { out = &outs[i]; break; }
    }
    if (!out) return msg_fmt("window-move-", d);

    Rect u = out->usable;
    int lo = rect_pos(a->r, is_y);
    int hi = lo + rect_size(a->r, is_y);
    int lead = sign > 0 ? hi : lo;
    int trail = sign > 0 ? lo : hi;
    int ulo = rect_pos(u, is_y);
    int uhi = ulo + rect_size(u, is_y);
    double screen = (double)((sign > 0 ? uhi - inset : ulo + inset) - lead) * sign;

    if (screen <= 0.5) {
        const Output *nxt = neighbour_output(outs, nouts, out->whole, d);
        if (!nxt) {
            if (screen < -0.5) {
                int delta = (int)llround(screen * sign);
                return send_action("window-move-by", a->id, true,
                                   is_y ? 0 : delta, is_y ? delta : 0, false, 0, 0);
            }
            return 0;
        }
        if (!g_dry_run && !out->focused) return 1;
        int p_off = rect_pos(a->r, p_is_y) - rect_pos(u, p_is_y);
        if (msg_fmt("window-move-to-output-", d) != 0) return 1;

        Window a_cur = *a;
        JVal *jw = NULL;
        if (!g_dry_run) {
            size_t nw2 = 0;
            Window *w2 = query_windows(&nw2, &jw);
            for (size_t i = 0; i < nw2; i++) {
                if (strcmp(w2[i].id, a->id) == 0) { a_cur = w2[i]; break; }
            }
            free(w2);
            for (size_t i = 0; i < nouts; i++) {
                if (strcmp(outs[i].name, a_cur.output) == 0) { nxt = &outs[i]; break; }
            }
        }
        Rect nu = nxt->usable;
        int off_pos = sign > 0 ? inset : rect_size(nu, is_y) - inset - rect_size(a_cur.r, is_y);
        int max_p = rect_size(nu, p_is_y) - inset - rect_size(a_cur.r, p_is_y);
        int off_ppos = p_off < max_p ? p_off : max_p;
        if (off_ppos < inset) off_ppos = inset;

        int mx = is_y ? off_ppos : off_pos;
        int my = is_y ? off_pos : off_ppos;
        int rc = send_action("window-move-to", a_cur.id, false, 0, 0, true, mx, my);
        free_jval(jw);
        return rc;
    }

    int plo = rect_pos(a->r, p_is_y);
    int phi = plo + rect_size(a->r, p_is_y);
    double stop = (double)STEP < screen ? (double)STEP : screen;

    for (size_t i = 0; i < nwins; i++) {
        const Window *w = &wins[i];
        if (!is_other(w, a, false)) continue;
        int wlo = rect_pos(w->r, is_y);
        int whi = wlo + rect_size(w->r, is_y);
        int wplo = rect_pos(w->r, p_is_y);
        int wphi = wplo + rect_size(w->r, p_is_y);

        int edges[4], targets[4], ntargets;
        if (wplo < phi + pad && wphi > plo - pad) {
            int near = sign > 0 ? wlo : whi;
            int far = sign > 0 ? whi : wlo;
            edges[0] = lead;  targets[0] = near - pad * sign;
            edges[1] = trail; targets[1] = far + pad * sign;
            ntargets = 2;
        } else {
            edges[0] = lead;  targets[0] = wlo;
            edges[1] = lead;  targets[1] = whi;
            edges[2] = trail; targets[2] = wlo;
            edges[3] = trail; targets[3] = whi;
            ntargets = 4;
        }
        for (int t = 0; t < ntargets; t++) {
            double dist = (double)(targets[t] - edges[t]) * sign;
            if (dist > 0.5 && dist < stop) stop = dist;
        }
    }
    int delta = (int)llround(stop * sign);
    return send_action("window-move-by", a->id, true,
                       is_y ? 0 : delta, is_y ? delta : 0, false, 0, 0);
}

static bool at_edge(Dir d, const Window *wins, size_t nwins, const Window *a) {
    if (d == DIR_LEFT || d == DIR_RIGHT) {
        for (size_t i = 0; i < nwins; i++) {
            const Window *w = &wins[i];
            if (w->floating || strcmp(w->id, a->id) == 0) continue;
            if (strcmp(w->output, a->output) != 0 || strcmp(w->workspace, a->workspace) != 0) continue;
            if (w->column == a->column) return false;
            if (d == DIR_LEFT && w->column <= a->column) return false;
            if (d == DIR_RIGHT && w->column >= a->column) return false;
        }
        return true;
    }
    if (a->tabbed) {
        int mn, mx;
        size_t cnt;
        group_tabs(wins, nwins, a, &mn, &mx, &cnt);
        if (cnt > 1) return false;
    }
    for (size_t i = 0; i < nwins; i++) {
        const Window *w = &wins[i];
        if (w->floating || strcmp(w->id, a->id) == 0) continue;
        if (strcmp(w->output, a->output) != 0 || strcmp(w->workspace, a->workspace) != 0) continue;
        if (w->column != a->column) continue;
        if (d == DIR_UP && w->row <= a->row) return false;
        if (d == DIR_DOWN && w->row >= a->row) return false;
    }
    return true;
}

static int move_to_output(Dir d) {
    int rc = msg_fmt("window-move-to-output-", d);
    if (rc != 0) return rc;
    if (d == DIR_RIGHT) return msg_simple("column-move-to-first");
    if (d == DIR_LEFT) return msg_simple("column-move-to-last");
    return 0;
}

static int do_move(Dir d, const Window *wins, size_t nwins, const Window *a,
                   const Output *outs, size_t nouts) {
    if (!a) return 0;
    if (a->floating) return move_floating(d, wins, nwins, a, outs, nouts);
    if (at_edge(d, wins, nwins, a)) return move_to_output(d);
    if (d == DIR_LEFT || d == DIR_RIGHT) return msg_fmt("window-consume-or-expel-", d);
    if (a->tabbed) {
        int mn, mx;
        size_t cnt;
        group_tabs(wins, nwins, a, &mn, &mx, &cnt);
        if (d == DIR_DOWN && a->tab_index < mx) return msg_simple("column-move-tab-next");
        if (d == DIR_UP && a->tab_index > mn) return msg_simple("column-move-tab-previous");
    }
    return msg_fmt("window-move-", d);
}

int main(int argc, char **argv) {
    const char *pos[2] = {NULL, NULL};
    int npos = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--dry-run") == 0) {
            g_dry_run = true;
        } else if (npos < 2) {
            pos[npos++] = argv[i];
        } else {
            npos++;
        }
    }

    Dir d;
    bool is_focus = (npos == 2 && strcmp(pos[0], "focus") == 0);
    bool is_move = (npos == 2 && strcmp(pos[0], "move") == 0);
    if ((!is_focus && !is_move) || !parse_dir(pos[1], &d)) {
        fprintf(stderr, "usage: nav <focus|move> <left|right|up|down> [--dry-run]\n");
        return 2;
    }

    g_launch_token = getenv("UMBRIEL_LAUNCH_TOKEN");

    size_t nwins = 0, nouts = 0;
    JVal *jw = NULL, *jo = NULL;
    Window *wins = query_windows(&nwins, &jw);
    Output *outs = query_outputs(&nouts, &jo);

    const Window *a = NULL;
    for (size_t i = 0; i < nwins; i++) {
        if (wins[i].active) { a = &wins[i]; break; }
    }
    const Output *fo = NULL;
    for (size_t i = 0; i < nouts; i++) {
        if (outs[i].focused) { fo = &outs[i]; break; }
    }
    if (fo && (!a || strcmp(a->output, fo->name) != 0)) {
        a = NULL;
        for (size_t i = 0; i < nwins; i++) {
            if (strcmp(wins[i].workspace, fo->active_workspace) == 0
                && wins[i].focused && !wins[i].minimized) {
                a = &wins[i];
                break;
            }
        }
    }

    int rc = is_focus ? do_focus(d, wins, nwins, a)
                      : do_move(d, wins, nwins, a, outs, nouts);

    free(wins);
    free(outs);
    free_jval(jw);
    free_jval(jo);
    return rc;
}
