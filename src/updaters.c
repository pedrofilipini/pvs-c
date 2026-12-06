/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Ported from pypvs 0.2.9 (https://github.com/SunStrong-Management/pypvs),
 * Copyright (c) 2025 SunStrong Management, MIT License. See THIRD_PARTY_NOTICES.md. */
/* updaters (*.py) : gateway, production_inverters, meter, ess, transfer_switch
 * plus the updater registry from pvs.py (UPDATERS / register_updater). */
#include "pvs_internal.h"

#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Registry                                                           */
/* ------------------------------------------------------------------ */
#define MAX_UPDATERS 64
static const pvs_updater_class *g_updaters[MAX_UPDATERS] = {
    &PVS_GATEWAY_UPDATER,
    &PVS_PRODUCTION_INVERTERS_UPDATER,
    &PVS_PRODUCTION_METERS_UPDATER,
    &PVS_ESS_UPDATER,
    &PVS_TRANSFER_SWITCH_UPDATER,
};
static size_t g_n_updaters = 5;

int pvs_register_updater(const pvs_updater_class *k)
{
    if (g_n_updaters >= MAX_UPDATERS) return -1;
    g_updaters[g_n_updaters++] = k;
    return 0;
}

/* UPDATERS.remove(updater): removes the first occurrence */
void pvs_unregister_updater(const pvs_updater_class *k)
{
    for (size_t i = 0; i < g_n_updaters; i++)
        if (g_updaters[i] == k) {
            memmove(&g_updaters[i], &g_updaters[i + 1], (g_n_updaters - i - 1) * sizeof g_updaters[0]);
            g_n_updaters--;
            return;
        }
}

const pvs_updater_class *const *pvs_get_updaters(size_t *n)
{
    *n = g_n_updaters;
    return g_updaters;
}

/* ------------------------------------------------------------------ */
/* Grouping helper shared by the match-based updaters                 */
/* ------------------------------------------------------------------ */
static int cmp_idx(const void *a, const void *b)
{
    int x = *(const int *)a, y = *(const int *)b;
    return (x > y) - (x < y);
}

pvs_err pvs_group_device_vars(const pvs_vars *flat, pvs_vars **out_items, int **out_idx, size_t *out_n)
{
    *out_items = NULL; *out_idx = NULL; *out_n = 0;
    int *idx = NULL;
    pvs_vars *items = NULL;
    size_t n = 0;
    pvs_err e = PVS_OK;

    for (size_t i = 0; i < flat->count; i++) {
        const char *key = flat->items[i].name;
        /* parts = key.split("/") */
        const char *parts[8];
        size_t plen[8], np = 0;
        const char *s = key;
        for (;;) {
            const char *sl = strchr(s, '/');
            size_t l = sl ? (size_t)(sl - s) : strlen(s);
            if (np < 8) { parts[np] = s; plen[np] = l; }
            np++;
            if (!sl) break;
            s = sl + 1;
        }
        if (np < 5) continue;
        /* idx = int(parts[4]) */
        char num[32];
        long long v;
        if (plen[4] >= sizeof num) { e = pvs_raise(PVS_ERR_VALUE, "invalid literal for int() with base 10: '%.*s'", (int)plen[4], parts[4]); goto fail; }
        memcpy(num, parts[4], plen[4]);
        num[plen[4]] = 0;
        if (pvs__py_int(num, &v)) { e = pvs_raise(PVS_ERR_VALUE, "invalid literal for int() with base 10: '%s'", num); goto fail; }
        /* param = parts[5] */
        if (np < 6) { e = pvs_raise(PVS_ERR_INDEX, "list index out of range"); goto fail; }
        char *param = pvs_strndup(parts[5], plen[5]);
        if (!param) { e = PVS_ERR_NOMEM; goto fail; }

        size_t k;
        for (k = 0; k < n; k++) if (idx[k] == (int)v) break;
        if (k == n) {
            int *ni = realloc(idx, (n + 1) * sizeof *ni);
            pvs_vars *nv = ni ? realloc(items, (n + 1) * sizeof *nv) : NULL;
            if (ni) idx = ni;
            if (!nv) { free(param); e = PVS_ERR_NOMEM; goto fail; }
            items = nv;
            idx[n] = (int)v;
            pvs_vars_init(&items[n]);
            n++;
        }
        int r = pvs_vars_set(&items[k], param, flat->items[i].value);
        free(param);
        if (r) { e = PVS_ERR_NOMEM; goto fail; }
    }
    /* sort by index (stable pairing of idx/items) */
    for (size_t a = 1; a < n; a++)
        for (size_t b = a; b > 0 && cmp_idx(&idx[b - 1], &idx[b]) > 0; b--) {
            int ti = idx[b]; idx[b] = idx[b - 1]; idx[b - 1] = ti;
            pvs_vars tv = items[b]; items[b] = items[b - 1]; items[b - 1] = tv;
        }
    *out_items = items; *out_idx = idx; *out_n = n;
    return PVS_OK;
fail:
    for (size_t k = 0; k < n; k++) pvs_vars_free(&items[k]);
    free(items);
    free(idx);
    return e;
}

/* ------------------------------------------------------------------ */
/* Gateway                                                            */
/* ------------------------------------------------------------------ */
static pvs_err gateway_probe(pvs_updater *self, unsigned discovered, unsigned *out)
{
    (void)discovered;
    pvs_log(PVS_LOG_DEBUG, "pypvs.updaters.gateway", "Probing PVS for gateway data. It is aways available.");
    self->supported_features |= PVS_FEATURE_GATEWAY;
    *out = self->supported_features;
    return PVS_OK;
}

static pvs_err gateway_update(pvs_updater *self, pvs_data_t *data)
{
    static const char *names[] = {
        "/sys/info/sys_type", "/sys/info/model", "/sys/info/hwrev", "/sys/info/sw_rev",
        "/sys/info/uptime", "/sys/info/lmac", "/sys/info/ram_usage", "/sys/info/flash_usage",
        "/sys/info/cpu_usage",
    };
    pvs_vars info;
    pvs_vars_init(&info);
    /* update individual vars and not by match as the match takes a long time */
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        char *v = NULL;
        pvs_err e = self->request_var(self->request_ctx, names[i], &v);
        if (e) { pvs_vars_free(&info); return e; }   /* exceptions propagate */
        pvs_vars_set(&info, names[i], v);
        free(v);
    }
    pvs_data_raw_set(data, PVS_VARS_MATCH_INFO, 0, &info, NULL, 1);
    pvs_gateway_from_varserver(&info, &data->gateway);
    data->has_gateway = 1;
    pvs_vars_free(&info);
    return PVS_OK;
}

const pvs_updater_class PVS_GATEWAY_UPDATER = { "PVSGatewayUpdater", gateway_probe, gateway_update, NULL };

/* ------------------------------------------------------------------ */
/* Generic match-based device updater                                 */
/* ------------------------------------------------------------------ */
typedef enum { DEV_INV, DEV_METER, DEV_ESS, DEV_TS } dev_kind;

static const struct {
    const char *match, *logger, *what;
    unsigned feature;
} DEV[] = {
    [DEV_INV]   = { PVS_VARS_MATCH_INVERTERS, "pypvs.updaters.production_inverters", "inverter", PVS_FEATURE_INVERTERS },
    [DEV_METER] = { PVS_VARS_MATCH_METERS, "pypvs.updaters.meter", "meter", PVS_FEATURE_METERING },
    [DEV_ESS]   = { PVS_VARS_MATCH_ESS, "pypvs.updaters.ess", "ESS", PVS_FEATURE_ESS },
    [DEV_TS]    = { PVS_VARS_MATCH_TRANSFER_SWITCH, "pypvs.updaters.transfer_switch", "transfer switch", PVS_FEATURE_TRANSFER_SWITCH },
};

static pvs_err dev_probe(dev_kind k, pvs_updater *self, unsigned *out)
{
    pvs_vars v;
    pvs_vars_init(&v);
    pvs_err e = self->request_vars(self->request_ctx, DEV[k].match, &v);
    pvs_vars_free(&v);
    *out = 0;
    if (e) {
        if (pvs_err_is_endpoint_probe(e)) {
            pvs_log(PVS_LOG_DEBUG, DEV[k].logger, "No %s found on varserver filter %s: %s",
                    DEV[k].what, DEV[k].match, pvs_last_error());
            return PVS_OK;  /* None */
        }
        return e;           /* other exceptions propagate out of probe() */
    }
    self->supported_features |= DEV[k].feature;
    *out = self->supported_features;
    return PVS_OK;
}

/* Insert/overwrite by serial number, preserving dict insertion order. */
#define DICT_PUT(arr, n, item)                                              \
    do {                                                                    \
        size_t _j;                                                          \
        for (_j = 0; _j < (n); _j++)                                        \
            if (!strcmp((arr)[_j].serial_number, (item).serial_number)) break; \
        (arr)[_j] = (item);                                                 \
        if (_j == (n)) (n)++;                                               \
    } while (0)

static pvs_err dev_update(dev_kind k, pvs_updater *self, pvs_data_t *data)
{
    pvs_vars flat;
    pvs_vars_init(&flat);
    pvs_err e = self->request_vars(self->request_ctx, DEV[k].match, &flat);
    if (e) {
        pvs_log(PVS_LOG_ERROR, DEV[k].logger, "Failed to request %s vars: %s", DEV[k].what, pvs_last_error());
        pvs_vars_free(&flat);
        return PVS_OK;
    }
    pvs_vars *items;
    int *idx;
    size_t n;
    e = pvs_group_device_vars(&flat, &items, &idx, &n);
    pvs_vars_free(&flat);
    if (e) {
        pvs_log(PVS_LOG_ERROR, DEV[k].logger, "Failed to process %s data: %s", DEV[k].what, pvs_last_error());
        return PVS_OK;
    }
    pvs_data_raw_set(data, DEV[k].match, 1, items, idx, n);

    /* {item["sn"]: Model.from_varserver(item)} -- KeyError if "sn" missing */
    for (size_t i = 0; i < n; i++) {
        int found;
        pvs_vars_get(&items[i], "sn", &found);
        if (!found) { e = pvs_raise(PVS_ERR_KEY, "'sn'"); goto out; }
    }
    switch (k) {
    case DEV_INV:
        free(data->inverters); data->n_inverters = 0;
        data->inverters = calloc(n ? n : 1, sizeof *data->inverters);
        for (size_t i = 0; i < n && data->inverters; i++) {
            pvs_inverter_t m; pvs_inverter_from_varserver(&items[i], &m);
            DICT_PUT(data->inverters, data->n_inverters, m);
        }
        break;
    case DEV_METER:
        free(data->meters); data->n_meters = 0;
        data->meters = calloc(n ? n : 1, sizeof *data->meters);
        for (size_t i = 0; i < n && data->meters; i++) {
            pvs_meter_t m; pvs_meter_from_varserver(&items[i], &m);
            DICT_PUT(data->meters, data->n_meters, m);
        }
        break;
    case DEV_ESS:
        free(data->ess); data->n_ess = 0;
        data->ess = calloc(n ? n : 1, sizeof *data->ess);
        for (size_t i = 0; i < n && data->ess; i++) {
            pvs_ess_t m; pvs_ess_from_varserver(&items[i], &m);
            DICT_PUT(data->ess, data->n_ess, m);
        }
        break;
    case DEV_TS:
        free(data->transfer_switches); data->n_transfer_switches = 0;
        data->transfer_switches = calloc(n ? n : 1, sizeof *data->transfer_switches);
        for (size_t i = 0; i < n && data->transfer_switches; i++) {
            pvs_transfer_switch_t m; pvs_transfer_switch_from_varserver(&items[i], &m);
            DICT_PUT(data->transfer_switches, data->n_transfer_switches, m);
        }
        break;
    }
out:
    for (size_t i = 0; i < n; i++) pvs_vars_free(&items[i]);
    free(items);
    free(idx);
    return e;
}

#define DEFINE_DEV_UPDATER(sym, name, kind)                                                     \
    static pvs_err sym##_probe(pvs_updater *s, unsigned d, unsigned *o) { (void)d; return dev_probe(kind, s, o); } \
    static pvs_err sym##_update(pvs_updater *s, pvs_data_t *d) { return dev_update(kind, s, d); } \
    const pvs_updater_class sym = { name, sym##_probe, sym##_update, NULL };

DEFINE_DEV_UPDATER(PVS_PRODUCTION_INVERTERS_UPDATER, "PVSProductionInvertersUpdater", DEV_INV)
DEFINE_DEV_UPDATER(PVS_PRODUCTION_METERS_UPDATER, "PVSProductionMetersUpdater", DEV_METER)
DEFINE_DEV_UPDATER(PVS_ESS_UPDATER, "PVSESSUpdater", DEV_ESS)
DEFINE_DEV_UPDATER(PVS_TRANSFER_SWITCH_UPDATER, "PVSTransferSwitchUpdater", DEV_TS)
