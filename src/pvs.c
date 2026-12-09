/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Ported from pypvs 0.2.9 (https://github.com/SunStrong-Management/pypvs),
 * Copyright (c) 2025 SunStrong Management, MIT License. See THIRD_PARTY_NOTICES.md. */
/* pvs.py : PVS   and   firmware.py : PVSFirmware */
#include "pvs_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define LOGGER "pypvs.pvs"

/* ------------------------------------------------------------------ */
/* PVSFirmware                                                        */
/* ------------------------------------------------------------------ */
void pvs_firmware_init(pvs_firmware *fw, pvs_request_var_fn rv, void *ctx)
{
    memset(fw, 0, sizeof *fw);
    fw->request_var = rv;
    fw->ctx = ctx;
}

void pvs_firmware_free(pvs_firmware *fw)
{
    free(fw->serial_number); free(fw->ssid); free(fw->lmac);
    fw->serial_number = fw->ssid = fw->lmac = NULL;
}

pvs_err pvs_firmware_setup(pvs_firmware *fw)
{
    static const char *names[3] = { "/sys/info/serialnum", "/sys/info/ssid", "/sys/info/lmac" };
    char **dst[3] = { &fw->serial_number, &fw->ssid, &fw->lmac };
    for (int i = 0; i < 3; i++) {
        char *v = NULL;
        pvs_err e = fw->request_var(fw->ctx, names[i], &v);
        if (e == PVS_ERR_KEY)
            return pvs_raise(PVS_ERR_FIRMWARE_CHECK, "Cannot extract system information from response %s", pvs_last_error());
        if (e) return e;
        free(*dst[i]);
        *dst[i] = v;
    }
    return PVS_OK;
}

const char *pvs_firmware_serial(const pvs_firmware *fw) { return fw->serial_number; }
const char *pvs_firmware_ssid(const pvs_firmware *fw) { return fw->ssid; }
const char *pvs_firmware_lmac(const pvs_firmware *fw) { return fw->lmac; }

/* ------------------------------------------------------------------ */
/* PVS                                                                */
/* ------------------------------------------------------------------ */
struct pvs {
    char *host;
    pvs_common_properties common;
    pvs_firmware firmware;
    int  probed;                  /* _supported_features is not None */
    time_t last_probe;            /* C port: see PVS_REPROBE_SECONDS */
    unsigned supported_features;
    pvs_updater *updaters;
    size_t n_updaters;
    pvs_data_t *data;
    pvs_fcgi_client *fcgi;
    char *token_secret;
};

static pvs_err rv_thunk(void *ctx, const char *name, char **out) { return pvs_get_varserver_var(ctx, name, out); }
static pvs_err rvs_thunk(void *ctx, const char *m, pvs_vars *out) { return pvs_get_varserver_vars(ctx, m, out); }

pvs_t *pvs_new(const char *host, const char *user, const char *password)
{
    pvs_t *p = calloc(1, sizeof *p);
    if (!p) return NULL;
    pvs_firmware_init(&p->firmware, rv_thunk, p);
    p->fcgi = pvs_fcgi_client_new(user ? user : "ssm_owner", password);
    if (!p->fcgi) { free(p); return NULL; }
    pvs_set_host(p, host);
    return p;
}

static void free_updaters(pvs_t *p)
{
    for (size_t i = 0; i < p->n_updaters; i++)
        if (p->updaters[i].klass->destroy) p->updaters[i].klass->destroy(&p->updaters[i]);
    free(p->updaters);
    p->updaters = NULL;
    p->n_updaters = 0;
}

void pvs_free(pvs_t *p)
{
    if (!p) return;
    free_updaters(p);
    pvs_data_free(p->data);
    pvs_fcgi_client_free(p->fcgi);
    pvs_firmware_free(&p->firmware);
    pvs_common_properties_reset_probe_properties(&p->common);
    free(p->host);
    free(p->token_secret);
    free(p);
}

void pvs_update_clients(pvs_t *p)
{
    char url[512];
    snprintf(url, sizeof url, "https://%s", p->host ? p->host : "None");
    pvs_fcgi_client_set_pvs_url(p->fcgi, url);
}

const char *pvs_host(const pvs_t *p) { return p->host; }

void pvs_set_host(pvs_t *p, const char *host)
{
    free(p->host);
    p->host = pvs_strdup(host);
    if (p->host && *p->host) pvs_update_clients(p);
}

pvs_fcgi_client *pvs_get_fcgi_client(pvs_t *p) { return p->fcgi; }

pvs_err pvs_get_varserver(pvs_t *p, const char *endpoint, const pvs_vars *params, pvs_json **out)
{
    pvs_err e = pvs_fcgi_client_execute_post_request(p->fcgi, endpoint, params, out);
    if (e == PVS_OK) return PVS_OK;
    if (e == PVS_ERR_FCGI_POST) return pvs_raise(PVS_ERR_COMMUNICATION, "POST request failed");
    if (e == PVS_ERR_FCGI_LOGIN) return pvs_raise(PVS_ERR_AUTHENTICATION, "Login to the PVS failed");
    /* keep the transport detail in the message, but the type is PVSError */
    return pvs_raise(PVS_ERR, "General error (%s)", pvs_last_error());
}

static pvs_err one_param(pvs_t *p, const char *k, const char *v, pvs_json **out)
{
    pvs_vars params;
    pvs_vars_init(&params);
    pvs_vars_set(&params, k, v);
    pvs_err e = pvs_get_varserver(p, "/vars", &params, out);
    pvs_vars_free(&params);
    return e;
}

pvs_err pvs_get_varserver_var(pvs_t *p, const char *varname, char **out_value)
{
    pvs_json *r;
    *out_value = NULL;
    pvs_err e = one_param(p, "name", varname, &r);
    if (e) return e;
    /* response_data["values"][0]["value"] */
    const pvs_json *values = pvs_json_get(r, "values"), *first, *value;
    if (r->type != PVS_JSON_OBJECT) e = pvs_raise(PVS_ERR_TYPE, "response is not an object");
    else if (!values) e = pvs_raise(PVS_ERR_DATA_FORMAT, "Cannot extract value from response {response_data}");
    else if (values->type != PVS_JSON_ARRAY) e = pvs_raise(PVS_ERR_TYPE, "'values' is not a list");
    else if (!(first = pvs_json_at(values, 0))) e = pvs_raise(PVS_ERR_INDEX, "list index out of range");
    else if (!(value = pvs_json_get(first, "value"))) e = pvs_raise(PVS_ERR_DATA_FORMAT, "Cannot extract value from response {response_data}");
    else {
        *out_value = pvs_json_to_pystr(value);
        pvs_log(PVS_LOG_DEBUG, LOGGER, "Received %s: %s", varname, *out_value ? *out_value : "None");
    }
    pvs_json_free(r);
    return e;
}

pvs_err pvs_get_varserver_vars(pvs_t *p, const char *match, pvs_vars *out)
{
    pvs_json *r;
    pvs_vars_init(out);
    pvs_err e = one_param(p, "match", match, &r);
    if (e) return e;
    const pvs_json *values = pvs_json_get(r, "values");
    if (r->type != PVS_JSON_OBJECT) e = pvs_raise(PVS_ERR_TYPE, "response is not an object");
    else if (!values) e = pvs_raise(PVS_ERR_DATA_FORMAT, "Cannot construct dictionary from response {response_data}");
    else {
        for (size_t i = 0; i < values->count; i++) {
            const pvs_json *it = values->items[i];
            const pvs_json *n = pvs_json_get(it, "name"), *v = pvs_json_get(it, "value");
            if (!n || !v) { e = pvs_raise(PVS_ERR_DATA_FORMAT, "Cannot construct dictionary from response {response_data}"); break; }
            char *ns = pvs_json_to_pystr(n), *vs = pvs_json_to_pystr(v);
            pvs_vars_set(out, ns ? ns : "None", vs);
            free(ns); free(vs);
        }
        if (!e) pvs_log(PVS_LOG_DEBUG, LOGGER, "Received %zu values", out->count);
    }
    if (e) pvs_vars_free(out);
    pvs_json_free(r);
    return e;
}

pvs_err pvs_discover(pvs_t *p)
{
    pvs_err e = pvs_firmware_setup(&p->firmware);
    if (e) return e;
    return pvs_fcgi_client_set_pvs_details(p->fcgi, p->firmware.serial_number);
}

pvs_err pvs_setup(pvs_t *p, const char *auth_password)
{
    if (!p->firmware.serial_number || !*p->firmware.serial_number) {
        pvs_err e = pvs_discover(p);
        if (e) return e;
    }
    if (auth_password && *auth_password) pvs_fcgi_client_set_auth_password(p->fcgi, auth_password);
    char *v = NULL;
    pvs_err e = pvs_get_varserver_var(p, PVS_VAR_UPTIME, &v);
    free(v);
    /* pypvs maps PVSFCGIClientPostError -> PVSAuthenticationError here, but
     * getVarserver has already converted it, so errors pass through as-is. */
    return e;
}

void pvs_set_token_secret(pvs_t *p, const char *s) { free(p->token_secret); p->token_secret = pvs_strdup(s); }

pvs_err pvs_generate_client_reference_id(pvs_t *p, char **out)
{
    *out = NULL;
    if (!p->firmware.serial_number || !*p->firmware.serial_number)
        return pvs_raise(PVS_ERR_AUTHENTICATION, "Cannot generate client reference id without a serial number");
    if (!p->token_secret)
        return pvs_raise(PVS_ERR_ATTRIBUTE, "'PVS' object has no attribute '_token_secret'");
    size_t l = strlen(p->firmware.serial_number) + 1 + strlen(p->token_secret);
    char *s = malloc(l + 1);
    if (!s) return PVS_ERR_NOMEM;
    snprintf(s, l + 1, "%s:%s", p->firmware.serial_number, p->token_secret);
    char *b = pvs_base64((unsigned char *)s, l);
    free(s);
    if (!b) return PVS_ERR_NOMEM;
    for (char *c = b; *c; c++) if (*c == '=') *c = '-';
    *out = b;
    return PVS_OK;
}

pvs_err pvs_validate(pvs_t *p) { return pvs_firmware_setup(&p->firmware); }

pvs_err pvs_probe(pvs_t *p)
{
    unsigned features = 0;
    size_t n;
    const pvs_updater_class *const *classes = pvs_get_updaters(&n);
    pvs_updater *ups = calloc(n ? n : 1, sizeof *ups);
    size_t nu = 0;
    if (!ups) return PVS_ERR_NOMEM;
    pvs_common_properties_reset_probe_properties(&p->common);

    for (size_t i = 0; i < n; i++) {
        pvs_updater u = {0};
        u.klass = classes[i];
        u.request_var = rv_thunk;
        u.request_vars = rvs_thunk;
        u.request_ctx = p;
        u.common_properties = &p->common;
        unsigned f = 0;
        pvs_err e = u.klass->probe(&u, features, &f);
        if (e) {
            if (u.klass->destroy) u.klass->destroy(&u);
            for (size_t k = 0; k < nu; k++) if (ups[k].klass->destroy) ups[k].klass->destroy(&ups[k]);
            free(ups);
            return e;
        }
        if (f) { features |= f; ups[nu++] = u; }
        else if (u.klass->destroy) u.klass->destroy(&u);
    }
    if (!(features & PVS_FEATURE_GATEWAY)) {
        for (size_t k = 0; k < nu; k++) if (ups[k].klass->destroy) ups[k].klass->destroy(&ups[k]);
        free(ups);
        return pvs_raise(PVS_ERR_PROBE_FAILED, "Unable to find gateway information");
    }
    free_updaters(p);
    p->updaters = ups;
    p->n_updaters = nu;
    p->supported_features = features;
    p->probed = 1;
    p->last_probe = time(NULL);
    return PVS_OK;
}

/* C port addition (not in pypvs): right after the PVS boots it answers with only
 * its own gateway data, before the inverters and meters show up in the
 * varserver. A probe made then finds no inverters or meters, and pypvs would
 * never look again, so the app would stay without per-panel and meter data
 * until restarted (seen after a power blink rebooted the PVS). While either is
 * missing, probe again now and then; a failed re-probe keeps the old updaters. */
#define PVS_REPROBE_SECONDS 300

static void reprobe_if_devices_missing(pvs_t *p)
{
    const unsigned want = PVS_FEATURE_INVERTERS | PVS_FEATURE_METERING;
    if ((p->supported_features & want) == want) return;
    if (time(NULL) - p->last_probe < PVS_REPROBE_SECONDS) return;
    unsigned before = p->supported_features;
    if (pvs_probe(p)) {
        p->last_probe = time(NULL);   /* try again after the next interval */
        pvs_log(PVS_LOG_DEBUG, LOGGER, "Re-probe for inverters and meters failed: %s", pvs_last_error());
        return;
    }
    if (p->supported_features != before)
        pvs_log(PVS_LOG_INFO, LOGGER, "PVS now reports more devices: features %u (was %u)",
                p->supported_features, before);
}

pvs_err pvs_update(pvs_t *p, const pvs_data_t **out)
{
    if (out) *out = NULL;
    if (!p->probed || !p->supported_features) {
        pvs_err e = pvs_probe(p);
        if (e) return e;
    } else {
        reprobe_if_devices_missing(p);
    }
    pvs_data_t *d = pvs_data_new();
    if (!d) return PVS_ERR_NOMEM;
    for (size_t i = 0; i < p->n_updaters; i++) {
        pvs_err e = p->updaters[i].klass->update(&p->updaters[i], d);
        if (e) { pvs_data_free(d); return e; }
    }
    pvs_data_free(p->data);
    p->data = d;
    if (out) *out = d;
    return PVS_OK;
}

const pvs_data_t *pvs_data(const pvs_t *p) { return p->data; }
const char *pvs_serial_number(const pvs_t *p) { return p->firmware.serial_number; }
const pvs_firmware *pvs_get_firmware(const pvs_t *p) { return &p->firmware; }
int pvs_supported_features(const pvs_t *p) { return p->probed ? (int)p->supported_features : -1; }

pvs_err pvs_enable_telemetry_websocket(pvs_t *p)
{
    pvs_json *r = NULL;
    pvs_err e = one_param(p, "set", "/sys/telemetryws/enable=1", &r);
    pvs_json_free(r);
    return e;
}

static pvs_err enable_thunk(void *user) { return pvs_enable_telemetry_websocket(user); }

pvs_websocket *pvs_get_websocket(pvs_t *p, int port)
{
    return pvs_ws_new(p->host, port > 0 ? port : 9002, enable_thunk, p);
}
