/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* libpvs extension: the legacy dl_cgi device list (not part of pypvs).
 *
 * Reply shape:
 *   {"devices": [ {"SERIAL": "...", "DEVICE_TYPE": "Inverter", "STATE": "working",
 *                  "DATATIME": "2026,11,29,23,23,10", "ltea_3phsum_kwh": "3969.17", ...},
 *                 ... ],
 *    "result": "succeed"}
 *
 * DATATIME / CURTIME are "YYYY,MM,DD,hh,mm,ss" in UTC. A device without
 * DATATIME has never delivered a measurement since the PVS started. */
#include "pvs_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

pvs_err pvs_get_dl_cgi(pvs_t *p, const char *endpoint, pvs_json **out)
{
    pvs_err e = pvs_fcgi_client_execute_get_request(pvs_get_fcgi_client(p), endpoint, out);
    if (e == PVS_OK) return PVS_OK;
    if (e == PVS_ERR_FCGI_POST) return pvs_raise(PVS_ERR_COMMUNICATION, "GET request failed (%s)", pvs_last_error());
    if (e == PVS_ERR_FCGI_LOGIN) return pvs_raise(PVS_ERR_AUTHENTICATION, "Login to the PVS failed");
    return e == PVS_ERR_NOMEM ? e : pvs_raise(PVS_ERR, "General error (%s)", pvs_last_error());
}

static int parse_datatime(const char *s, int64_t *out)
{
    int Y, M, D, h, m, sec;
    char iso[32];
    if (!s || sscanf(s, "%d,%d,%d,%d,%d,%d", &Y, &M, &D, &h, &m, &sec) != 6) return -1;
    snprintf(iso, sizeof iso, "%04d-%02d-%02dT%02d:%02d:%02dZ", Y, M, D, h, m, sec);
    return pvs_parse_iso_utc(iso, out);
}

void pvs_device_list_free(pvs_device_list *l)
{
    if (!l) return;
    for (size_t i = 0; i < l->count; i++) pvs_vars_free(&l->items[i].fields);
    free(l->items);
    l->items = NULL;
    l->count = 0;
}

pvs_err pvs_get_device_list(pvs_t *p, pvs_device_list *out)
{
    out->items = NULL;
    out->count = 0;
    pvs_json *r;
    pvs_err e = pvs_get_dl_cgi(p, "/cgi-bin/dl_cgi/devices/list", &r);
    if (e) return e;
    const pvs_json *devs = pvs_json_get(r, "devices");
    if (!devs || devs->type != PVS_JSON_ARRAY) {
        pvs_json_free(r);
        return pvs_raise(PVS_ERR_DATA_FORMAT, "device list reply has no 'devices' array");
    }
    out->items = calloc(devs->count ? devs->count : 1, sizeof *out->items);
    if (!out->items) { pvs_json_free(r); return PVS_ERR_NOMEM; }
    for (size_t i = 0; i < devs->count; i++) {
        const pvs_json *d = devs->items[i];
        if (d->type != PVS_JSON_OBJECT) continue;
        pvs_device_t *o = &out->items[out->count++];
        pvs_vars_init(&o->fields);
        for (size_t k = 0; k < d->count; k++) {
            char *v = pvs_json_to_pystr(d->items[k]);
            pvs_vars_set(&o->fields, d->keys[k], v);
            free(v);
        }
        const pvs_vars *f = &o->fields;
        pvs_strlcpy(o->serial, pvs_str_var(f, "SERIAL", ""), sizeof o->serial);
        pvs_strlcpy(o->device_type, pvs_str_var(f, "DEVICE_TYPE", ""), sizeof o->device_type);
        pvs_strlcpy(o->type, pvs_str_var(f, "TYPE", ""), sizeof o->type);
        pvs_strlcpy(o->model, pvs_str_var(f, "MODEL", ""), sizeof o->model);
        pvs_strlcpy(o->panel, pvs_str_var(f, "PANEL", ""), sizeof o->panel);
        pvs_strlcpy(o->descr, pvs_str_var(f, "DESCR", ""), sizeof o->descr);
        pvs_strlcpy(o->state, pvs_str_var(f, "STATE", ""), sizeof o->state);
        pvs_strlcpy(o->state_descr, pvs_str_var(f, "STATEDESCR", ""), sizeof o->state_descr);
        pvs_strlcpy(o->sw_version, pvs_str_var(f, "SWVER", ""), sizeof o->sw_version);
        pvs_strlcpy(o->hw_version, pvs_str_var(f, "hw_version", pvs_str_var(f, "HWVER", "")), sizeof o->hw_version);
        o->has_data = parse_datatime(pvs_str_var(f, "DATATIME", NULL), &o->data_time) == 0;
        if (!o->has_data) o->data_time = 0;
        o->lifetime_kwh = pvs_float_var(f, "ltea_3phsum_kwh", PVS_NONE);
        o->power_kw = pvs_float_var(f, "p_3phsum_kw", PVS_NONE);
    }
    pvs_json_free(r);
    return PVS_OK;
}
