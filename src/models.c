/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Ported from pypvs 0.2.9 (https://github.com/SunStrong-Management/pypvs),
 * Copyright (c) 2025 SunStrong Management, MIT License. See THIRD_PARTY_NOTICES.md. */
/* models (*.py) : gateway, inverter, meter, ess, transfer_switch, pvs, common, livedata */
#include "pvs_internal.h"
#include "compat.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* str_var(...).strip() into a fixed buffer */
static void copy_strip(char *dst, size_t n, const char *s)
{
    while (*s && isspace((unsigned char)*s)) s++;
    size_t l = strlen(s);
    while (l && isspace((unsigned char)s[l - 1])) l--;
    if (l >= n) l = n - 1;
    memcpy(dst, s, l);
    dst[l] = 0;
}

/* msmtEps parse: strptime("%Y-%m-%dT%H:%M:%SZ"), 0 on any failure */
static int64_t report_date(const pvs_vars *d)
{
    int64_t t;
    return pvs_parse_iso_utc(pvs_str_var(d, "msmtEps", "1970-01-01T00:00:00Z"), &t) ? 0 : t;
}

#define F(key, def) pvs_float_var(data, key, def)
#define S(dst, key) pvs_strlcpy(dst, pvs_str_var(data, key, ""), sizeof dst)

void pvs_gateway_from_varserver(const pvs_vars *data, pvs_gateway_t *o)
{
    memset(o, 0, sizeof *o);
    char hw[PVS_STR];
    copy_strip(o->pvs_type, sizeof o->pvs_type, pvs_str_var(data, "/sys/info/model", ""));
    copy_strip(hw, sizeof hw, pvs_str_var(data, "/sys/info/hwrev", ""));
    copy_strip(o->model, sizeof o->model, pvs_str_var(data, "/sys/info/sys_type", ""));
    snprintf(o->hardware_version, sizeof o->hardware_version, "%s %s", o->pvs_type, hw);
    S(o->software_version, "/sys/info/sw_rev");
    o->uptime_s = F("/sys/info/uptime", 0.0);
    S(o->mac, "/sys/info/lmac");
    o->ram_usage_percent = pvs_int_var(data, "/sys/info/ram_usage", 0);
    o->flash_usage_percent = pvs_int_var(data, "/sys/info/flash_usage", 0);
    o->cpu_usage_percent = pvs_int_var(data, "/sys/info/cpu_usage", 0);
}

void pvs_inverter_from_varserver(const pvs_vars *data, pvs_inverter_t *o)
{
    memset(o, 0, sizeof *o);
    o->last_report_date = report_date(data);
    S(o->serial_number, "sn");
    S(o->model, "prodMdlNm");
    o->last_report_kw = F("p3phsumKw", 0.0);
    o->last_report_voltage_v = F("vln3phavgV", 0.0);
    o->last_report_current_a = F("i3phsumA", 0.0);
    o->last_report_frequency_hz = F("freqHz", 0.0);
    o->last_report_temperature_c = F("tHtsnkDegc", 0.0);
    o->lte_kwh = F("ltea3phsumKwh", 0.0);
    o->last_mppt_voltage_v = F("vMppt1V", 0.0);
    o->last_mppt_current_a = F("iMppt1A", 0.0);
    o->last_mppt_power_kw = F("pMppt1Kw", 0.0);
}

void pvs_meter_from_varserver(const pvs_vars *data, pvs_meter_t *o)
{
    memset(o, 0, sizeof *o);
    o->last_report_date = report_date(data);
    S(o->serial_number, "sn");
    S(o->model, "prodMdlNm");
    o->power_3ph_kw = F("p3phsumKw", 0.0);
    o->voltage_3ph_v = F("vln3phavgV", 0.0);
    o->current_3ph_a = F("i3phsumA", 0.0);
    o->freq_hz = F("freqHz", 0.0);
    o->lte_3ph_kwh = F("ltea3phsumKwh", 0.0);
    o->ct_scale_factor = F("ctSclFctr", 1.0);
    o->i1_a = F("i1A", 0.0);
    o->i2_a = F("i2A", 0.0);
    o->neg_lte_kwh = F("negLtea3phsumKwh", 0.0);
    o->net_lte_kwh = F("netLtea3phsumKwh", 0.0);
    o->p1_kw = F("p1Kw", 0.0);
    o->p2_kw = F("p2Kw", 0.0);
    o->pos_lte_kwh = F("posLtea3phsumKwh", 0.0);
    o->q3phsum_kvar = F("q3phsumKvar", 0.0);
    o->s3phsum_kva = F("s3phsumKva", 0.0);
    o->tot_pf_ratio = F("totPfRto", 0.0);
    o->v12_v = F("v12V", 0.0);
    o->v1n_v = F("v1nV", 0.0);
    o->v2n_v = F("v2nV", 0.0);
}

void pvs_ess_from_varserver(const pvs_vars *data, pvs_ess_t *o)
{
    memset(o, 0, sizeof *o);
    o->last_report_date = report_date(data);
    S(o->serial_number, "sn");
    S(o->model, "prodMdlNm");
    o->power_3ph_kw = F("p3phsumKw", 0.0);
    o->neg_lte_kwh = F("negLtea3phsumKwh", 0.0);
    o->pos_lte_kwh = F("posLtea3phsumKwh", 0.0);
    o->v1n_v = F("v1nV", 0.0);
    o->v2n_v = F("v2nV", 0.0);
    S(o->op_mode, "opMode");
    o->soc_val = F("socVal", 0.0) * 100.0;
    o->customer_soc_val = F("customerSocVal", 0.0) * 100.0;
    o->soh_val = F("sohVal", 0.0) * 100.0;
    o->t_invtr_degc = F("tInvtrDegc", 0.0);
    o->v_batt_v = F("vBattV", 0.0);
    o->chrg_limit_pmax_kw = F("chrgLimitPmaxKw", 0.0);
    o->dischrg_lim_pmax_kw = F("dischrgLimPmaxKw", 0.0);
    o->max_t_batt_cell_degc = F("maxTBattCellDegc", 0.0);
    o->min_t_batt_cell_degc = F("minTBattCellDegc", 0.0);
    o->max_v_batt_cell_v = F("maxVBattCellV", 0.0);
    o->min_v_batt_cell_v = F("minVBattCellV", 0.0);
}

void pvs_transfer_switch_from_varserver(const pvs_vars *data, pvs_transfer_switch_t *o)
{
    memset(o, 0, sizeof *o);
    o->last_report_date = report_date(data);
    S(o->serial_number, "sn");
    S(o->model, "prodMdlNm");
    S(o->mid_state, "midStEnum");
    S(o->pvd1_state, "pvd1StEnum");
    o->temperature_c = F("tDegc", 0.0);
    o->v1n_grid_v = F("v1nGridV", 0.0);
    o->v1n_v = F("v1nV", 0.0);
    o->v2n_grid_v = F("v2nGridV", 0.0);
    o->v2n_v = F("v2nV", 0.0);
    o->v_supply_v = F("vSpplyV", 0.0);
}

/* ------------------------------------------------------------------ */
/* models/pvs.py : PVSData                                            */
/* ------------------------------------------------------------------ */
pvs_data_t *pvs_data_new(void) { return calloc(1, sizeof(pvs_data_t)); }

static void raw_entry_free(pvs_raw_entry *e)
{
    for (size_t i = 0; i < e->count; i++) pvs_vars_free(&e->items[i]);
    free(e->items);
    free(e->indexes);
    free(e->key);
}

void pvs_data_free(pvs_data_t *d)
{
    if (!d) return;
    free(d->inverters); free(d->meters); free(d->ess); free(d->transfer_switches);
    for (size_t i = 0; i < d->n_raw; i++) raw_entry_free(&d->raw[i]);
    free(d->raw);
    free(d);
}

const pvs_raw_entry *pvs_data_raw_get(const pvs_data_t *d, const char *key)
{
    for (size_t i = 0; i < d->n_raw; i++)
        if (!strcmp(d->raw[i].key, key)) return &d->raw[i];
    return NULL;
}

int pvs_data_raw_set(pvs_data_t *d, const char *key, int is_list, const pvs_vars *items,
                     const int *indexes, size_t count)
{
    pvs_raw_entry ne = {0};
    ne.key = pvs_strdup(key);
    ne.is_list = is_list;
    ne.count = count;
    ne.items = calloc(count ? count : 1, sizeof *ne.items);
    ne.indexes = calloc(count ? count : 1, sizeof *ne.indexes);
    if (!ne.key || !ne.items || !ne.indexes) { raw_entry_free(&ne); return -1; }
    for (size_t i = 0; i < count; i++) {
        if (pvs_vars_copy(&ne.items[i], &items[i])) { ne.count = i; raw_entry_free(&ne); return -1; }
        ne.indexes[i] = indexes ? indexes[i] : (int)i;
    }
    for (size_t i = 0; i < d->n_raw; i++)
        if (!strcmp(d->raw[i].key, key)) { raw_entry_free(&d->raw[i]); d->raw[i] = ne; return 0; }
    pvs_raw_entry *nr = realloc(d->raw, (d->n_raw + 1) * sizeof *nr);
    if (!nr) { raw_entry_free(&ne); return -1; }
    d->raw = nr;
    d->raw[d->n_raw++] = ne;
    return 0;
}

int pvs_data_raw_equal(const pvs_data_t *a, const pvs_data_t *b)
{
    if (a->n_raw != b->n_raw) return 0;
    for (size_t i = 0; i < a->n_raw; i++) {
        const pvs_raw_entry *x = &a->raw[i], *y = pvs_data_raw_get(b, x->key);
        if (!y || x->is_list != y->is_list || x->count != y->count) return 0;
        for (size_t k = 0; k < x->count; k++)
            if (!pvs_vars_equal(&x->items[k], &y->items[k])) return 0;
    }
    return 1;
}

const pvs_inverter_t *pvs_data_inverter(const pvs_data_t *d, const char *sn)
{
    for (size_t i = 0; i < d->n_inverters; i++)
        if (!strcmp(d->inverters[i].serial_number, sn)) return &d->inverters[i];
    return NULL;
}

const pvs_meter_t *pvs_data_meter(const pvs_data_t *d, const char *sn)
{
    for (size_t i = 0; i < d->n_meters; i++)
        if (!strcmp(d->meters[i].serial_number, sn)) return &d->meters[i];
    return NULL;
}

/* models/common.py */
void pvs_common_properties_reset_probe_properties(pvs_common_properties *c)
{
    for (size_t i = 0; i < c->n_production_fallback_list; i++) free(c->production_fallback_list[i]);
    free(c->production_fallback_list);
    c->production_fallback_list = NULL;
    c->n_production_fallback_list = 0;
}

/* ------------------------------------------------------------------ */
/* models/livedata.py : PVSLiveData                                   */
/* ------------------------------------------------------------------ */
const pvs_livedata_field PVS_LIVEDATA_FIELD_DEFINITIONS[] = {
    { "time", "/sys/livedata/time", "time", PVS_LD_TIMESTAMP },
    { "pv_p", "/sys/livedata/pv_p", "pv_p", PVS_LD_NUMERIC },
    { "pv_en", "/sys/livedata/pv_en", "pv_en", PVS_LD_NUMERIC },
    { "net_p", "/sys/livedata/net_p", "net_p", PVS_LD_NUMERIC },
    { "net_en", "/sys/livedata/net_en", "net_en", PVS_LD_NUMERIC },
    { "site_load_p", "/sys/livedata/site_load_p", "site_load_p", PVS_LD_NUMERIC },
    { "site_load_en", "/sys/livedata/site_load_en", "site_load_en", PVS_LD_NUMERIC },
    { "ess_en", "/sys/livedata/ess_en", "ess_en", PVS_LD_NUMERIC },
    { "ess_p", "/sys/livedata/ess_p", "ess_p", PVS_LD_NUMERIC },
    { "soc", "/sys/livedata/soc", "soc", PVS_LD_NUMERIC },
    { "backupTimeRemaining", "/sys/livedata/backupTimeRemaining", "backup_time_remaining", PVS_LD_NUMERIC },
    { "midstate", "/sys/livedata/midstate", "midstate", PVS_LD_STRING },
};
const size_t PVS_LIVEDATA_FIELD_COUNT = sizeof PVS_LIVEDATA_FIELD_DEFINITIONS / sizeof PVS_LIVEDATA_FIELD_DEFINITIONS[0];

void pvs_live_data_init(pvs_live_data_t *ld)
{
    memset(ld, 0, sizeof *ld);
    ld->pv_p = ld->pv_en = ld->net_p = ld->net_en = ld->site_load_p = ld->site_load_en = PVS_NONE;
    ld->ess_en = ld->ess_p = ld->soc = ld->backup_time_remaining = PVS_NONE;
}

/* pointer to the numeric attribute for a field index (NULL for time/midstate) */
double *pvs__ld_num(pvs_live_data_t *ld, const char *attr)
{
    if (!strcmp(attr, "pv_p")) return &ld->pv_p;
    if (!strcmp(attr, "pv_en")) return &ld->pv_en;
    if (!strcmp(attr, "net_p")) return &ld->net_p;
    if (!strcmp(attr, "net_en")) return &ld->net_en;
    if (!strcmp(attr, "site_load_p")) return &ld->site_load_p;
    if (!strcmp(attr, "site_load_en")) return &ld->site_load_en;
    if (!strcmp(attr, "ess_en")) return &ld->ess_en;
    if (!strcmp(attr, "ess_p")) return &ld->ess_p;
    if (!strcmp(attr, "soc")) return &ld->soc;
    if (!strcmp(attr, "backup_time_remaining")) return &ld->backup_time_remaining;
    return NULL;
}

double pvs_live_data_parse_numeric(const char *v)
{
    double d;
    if (!v) return PVS_NONE;
    if (!pvs_stricmp(v, "nan") || !pvs_stricmp(v, "null") || !*v) return PVS_NONE;
    return pvs__py_float(v, &d) ? PVS_NONE : d;
}

/* returns 1 and *out on success, 0 for None */
int pvs__validate_ts(double ts, int64_t *out)
{
    double now = (double)pvs_now_utc();
    if (ts < 0 || ts > now + 365.0 * 24 * 3600) return 0;
    *out = (int64_t)ts;
    return 1;
}

int pvs_live_data_parse_timestamp(const char *v, int64_t *out)
{
    long long t;
    if (!v || pvs__py_int(v, &t)) return 0;
    double ts = (double)t, now = (double)pvs_now_utc();
    if (ts > now + 365.0 * 24 * 3600) ts /= 1000.0;   /* milliseconds */
    return pvs__validate_ts(ts, out);
}

void pvs_live_data_from_varserver(const pvs_vars *data, pvs_live_data_t *o)
{
    pvs_live_data_init(o);
    for (size_t i = 0; i < PVS_LIVEDATA_FIELD_COUNT; i++) {
        const pvs_livedata_field *f = &PVS_LIVEDATA_FIELD_DEFINITIONS[i];
        const char *v = pvs_vars_get(data, f->var_path, NULL);
        if (f->type == PVS_LD_TIMESTAMP) o->has_time = pvs_live_data_parse_timestamp(v, &o->time);
        else if (f->type == PVS_LD_NUMERIC) *pvs__ld_num(o, f->attr_name) = pvs_live_data_parse_numeric(v);
        else if (v) { o->has_midstate = 1; pvs_strlcpy(o->midstate, v, sizeof o->midstate); }
    }
}

int pvs_live_data_get(const pvs_live_data_t *ld, const char *var_name, pvs_ld_value *out)
{
    for (size_t i = 0; i < PVS_LIVEDATA_FIELD_COUNT; i++) {
        const pvs_livedata_field *f = &PVS_LIVEDATA_FIELD_DEFINITIONS[i];
        if (strcmp(f->var_path, var_name)) continue;
        out->type = f->type;
        if (f->type == PVS_LD_TIMESTAMP) { out->ts = ld->time; return ld->has_time; }
        if (f->type == PVS_LD_STRING) { out->str = ld->midstate; return ld->has_midstate; }
        out->num = *pvs__ld_num((pvs_live_data_t *)ld, f->attr_name);
        return !PVS_IS_NONE(out->num);
    }
    return 0;
}
