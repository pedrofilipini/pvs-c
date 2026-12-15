/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* pvsapp_map.inc - the roof map from a panel layout file.
 *
 * panel_layout in pvsapp.ini is either rows typed in ("- 12 34 - / 21 43 65 87", see
 * pvsapp.ini.example) or the path of a CSV file with each panel's position, as the SunStrong
 * app's panel map has it: a first line naming the columns serial_number (or serial), x, y and
 * rotation (degrees), then one line per panel. x grows to the right and y downwards.
 *
 * With a file, pvsapp
 *   - works out the rows from the positions, turned upright by the panels' rotation, so the row
 *     and position labels and the roof order everywhere are as with typed rows (layout_grid(),
 *     whole serial numbers as the tokens);
 *   - sends the positions for drawing the roof as it is (panel_map_json): each panel's centre
 *     and rotation, and the spacing of panels in a row (w) and of rows (h), gaps included.
 *
 * #included by windows/app/pvsapp.c, linux/pvsapp.c and macos/pvsapp.c before api_state;
 * panel_map_load() runs once at start. */

#define MAP_MAX 256
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct { char sn[40]; double x, y, rot, u, v, az; int row, col; } map_panel;   /* az: -1 none */
static map_panel g_map[MAP_MAX];
static int g_map_n;
static double g_map_w, g_map_h;
static char g_map_grid[MAP_MAX * 44 + 64];

/* panel_layout names a file (it ends in .csv) */
static int map_is_file(const char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '"')) n--;
    return n > 4 && s[n - 4] == '.' && tolower((unsigned char)s[n - 3]) == 'c'
        && tolower((unsigned char)s[n - 2]) == 's' && tolower((unsigned char)s[n - 1]) == 'v';
}

/* the rows for the rest of pvsapp: the typed ones, or those worked out from the file */
static const char *layout_grid(void)
{
    if (g_map_n) return g_map_grid;
    return map_is_file(CFG.panel_layout) ? "" : CFG.panel_layout;
}

static int map_cmp_d(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

static double map_median(double *v, int n)
{
    if (!n) return 0;
    qsort(v, (size_t)n, sizeof *v, map_cmp_d);
    return v[n / 2];
}

static int map_cmp_v(const void *a, const void *b)
{
    double x = ((const map_panel *)a)->v, y = ((const map_panel *)b)->v;
    return x < y ? -1 : x > y;
}

/* split a CSV line in place (no quoted commas in this file) */
static int map_cells(char *line, char **cell, int max)
{
    int n = 0;
    for (char *p = line; n < max;) {
        while (*p == ' ' || *p == '"') p++;
        cell[n++] = p;
        char *e = p + strcspn(p, ",");
        char *z = e;
        while (z > p && (z[-1] == ' ' || z[-1] == '"' || z[-1] == '\r')) z--;
        int last = *e != ',';
        *z = 0;
        if (last) break;
        p = e + 1;
    }
    return n;
}

/* read the file and work out rows, columns and spacing; logs what it found */
static void panel_map_load(void)
{
    g_map_n = 0;
    g_map_grid[0] = 0;
    if (!map_is_file(CFG.panel_layout)) return;
    char path[1024];
    snprintf(path, sizeof path, "%s", CFG.panel_layout);
    for (size_t n = strlen(path); n && (path[n - 1] == ' ' || path[n - 1] == '"'); ) path[--n] = 0;
    const char *pp = path;
    while (*pp == '"' || *pp == ' ') pp++;
    FILE *f = fopen(pp, "rb");
    if (!f) { LOG_WARN("Roof map: cannot open %s (panel_layout); the panels are shown in serial order", pp); return; }
    static char buf[65536];
    size_t len = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[len] = 0;
    char *line = buf, *next, *cell[16];
    if (len >= 3 && !memcmp(line, "\xEF\xBB\xBF", 3)) line += 3;
    int cs = -1, cx = -1, cy = -1, cr = -1, ca = -1;
    for (int first = 1; line && *line; line = next, first = 0) {
        next = line + strcspn(line, "\n");
        if (*next) *next++ = 0;
        int n = map_cells(line, cell, 16);
        if (first) {
            for (int i = 0; i < n; i++) {
                for (char *c = cell[i]; *c; c++) *c = (char)tolower((unsigned char)*c);
                if (!strcmp(cell[i], "serial_number") || !strcmp(cell[i], "serial")) cs = i;
                else if (!strcmp(cell[i], "x")) cx = i;
                else if (!strcmp(cell[i], "y")) cy = i;
                else if (!strcmp(cell[i], "rotation")) cr = i;
                else if (!strcmp(cell[i], "azimuth")) ca = i;      /* which way it faces (pvsapp_groups.inc) */
            }
            if (cs < 0 || cx < 0 || cy < 0) {
                LOG_WARN("Roof map: %s needs columns serial_number, x and y (and rotation)", pp);
                return;
            }
            continue;
        }
        if (n <= cs || n <= cx || n <= cy || g_map_n >= MAP_MAX) continue;
        const char *sn = cell[cs];
        size_t sl = strlen(sn);
        if (sl < 4 || sl >= sizeof g_map[0].sn || strspn(sn, "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz") != sl) continue;
        char *e1, *e2;
        double x = strtod(cell[cx], &e1), y = strtod(cell[cy], &e2);
        if (e1 == cell[cx] || e2 == cell[cy] || !isfinite(x) || !isfinite(y)) continue;
        double r = cr >= 0 && cr < n && cell[cr][0] ? strtod(cell[cr], NULL) : 0;
        map_panel *m = &g_map[g_map_n++];
        snprintf(m->sn, sizeof m->sn, "%s", sn);
        m->x = x; m->y = y; m->rot = isfinite(r) ? fmod(fmod(r, 360) + 360, 360) : 0;
        char *ea = NULL;
        double az = ca >= 0 && ca < n && cell[ca][0] ? strtod(cell[ca], &ea) : -1;
        m->az = ea && ea != cell[ca] && isfinite(az) ? fmod(fmod(az, 360) + 360, 360) : -1;
    }
    if (!g_map_n) { LOG_WARN("Roof map: no panels in %s", pp); return; }

    /* turned upright: u along a row, v across the rows (the panels' rotation, modulo 180) */
    double a = fmod(g_map[0].rot, 180) * M_PI / 180;
    for (int i = 0; i < g_map_n; i++) {
        g_map[i].u = g_map[i].x * cos(a) + g_map[i].y * sin(a);
        g_map[i].v = -g_map[i].x * sin(a) + g_map[i].y * cos(a);
    }
    /* the usual distance to the nearest panel: what counts as "the same row" */
    static double d[MAP_MAX];
    for (int i = 0; i < g_map_n; i++) {
        double m = INFINITY;
        for (int j = 0; j < g_map_n; j++)
            if (j != i) m = fmin(m, hypot(g_map[i].x - g_map[j].x, g_map[i].y - g_map[j].y));
        d[i] = isfinite(m) ? m : 1;
    }
    double nearest = map_median(d, g_map_n), tol = nearest * 0.5;
    qsort(g_map, (size_t)g_map_n, sizeof *g_map, map_cmp_v);
    static double rowv[MAP_MAX], du[MAP_MAX];
    int rows = 0, ndu = 0;
    for (int i = 0, start = 0; i < g_map_n; i++) {
        if (i && g_map[i].v - g_map[i - 1].v > tol) {                  /* a new row */
            double s = 0;
            for (int k = start; k < i; k++) s += g_map[k].v;
            rowv[rows++] = s / (i - start);
            start = i;
        }
        g_map[i].row = rows;
        if (i == g_map_n - 1) {
            double s = 0;
            for (int k = start; k <= i; k++) s += g_map[k].v;
            rowv[rows++] = s / (i - start + 1);
        }
    }
    double umin = INFINITY;
    for (int i = 0; i < g_map_n; i++) {
        umin = fmin(umin, g_map[i].u);
        for (int j = 0; j < g_map_n; j++)
            if (g_map[j].row == g_map[i].row && g_map[j].u > g_map[i].u + tol) {
                double best = g_map[j].u - g_map[i].u;
                for (int k = 0; k < g_map_n; k++)
                    if (g_map[k].row == g_map[i].row && g_map[k].u > g_map[i].u + tol) best = fmin(best, g_map[k].u - g_map[i].u);
                du[ndu++] = best;
                break;
            }
    }
    g_map_w = ndu ? map_median(du, ndu) : nearest;
    static double dv[MAP_MAX];
    for (int r = 1; r < rows; r++) dv[r - 1] = rowv[r] - rowv[r - 1];
    g_map_h = rows > 1 ? map_median(dv, rows - 1) : nearest;
    int cols = 0;
    for (int i = 0; i < g_map_n; i++) {
        g_map[i].col = (int)lround((g_map[i].u - umin) / g_map_w);
        if (g_map[i].col + 1 > cols) cols = g_map[i].col + 1;
    }
    if (cols > 64) {
        LOG_WARN("Roof map: the positions in %s don't form rows (%d columns); the panels are shown in serial order", pp, cols);
        g_map_n = 0;
        return;
    }
    size_t o = 0;
    for (int r = 0; r < rows; r++) {
        o += (size_t)snprintf(g_map_grid + o, sizeof g_map_grid - o, "%s", r ? " / " : "");
        for (int c = 0; c < cols && o < sizeof g_map_grid; c++) {
            const char *tok = "-";
            for (int i = 0; i < g_map_n; i++) if (g_map[i].row == r && g_map[i].col == c) tok = g_map[i].sn;
            o += (size_t)snprintf(g_map_grid + o, sizeof g_map_grid - o, "%s%s", c ? " " : "", tok);
        }
    }
    LOG_INFO("Roof map: %d panels in %d rows from %s", g_map_n, rows, pp);
}

/* "<key>":{"w":..,"h":..,"panels":[["serial",x,y,rotation],..]}, -- nothing without a file */
static void panel_map_json(sb *b, const char *key)
{
    if (!g_map_n) return;
    sb_printf(b, "\"%s\":{\"w\":%.2f,\"h\":%.2f,\"panels\":[", key, g_map_w, g_map_h);
    for (int i = 0; i < g_map_n; i++)
        sb_printf(b, "%s[\"%s\",%.2f,%.2f,%.1f]", i ? "," : "", g_map[i].sn, g_map[i].x, g_map[i].y, g_map[i].rot);
    sb_puts(b, "]},");
}
