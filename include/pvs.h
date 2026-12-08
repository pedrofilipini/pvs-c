/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Ported from pypvs 0.2.9 (https://github.com/SunStrong-Management/pypvs),
 * Copyright (c) 2025 SunStrong Management, MIT License. See THIRD_PARTY_NOTICES.md. */
/*
 * libpvs - C port of pypvs 0.2.9 (SunStrong-Management/pypvs)
 *
 * Talks to a SunStrong/SunPower PVS5/PVS6 gateway over its local API:
 *   - HTTPS FCGI varserver  (https://<host>/vars, login via /auth?login)
 *   - telemetry WebSocket   (ws://<host>:9002)
 *
 * Mapping from Python to C
 * ------------------------
 *   Python                                C
 *   ------------------------------------  ------------------------------------
 *   exceptions (PVSError, ...)            pvs_err return codes + pvs_last_error()
 *   ENDPOINT_PROBE_EXCEPTIONS             pvs_err_is_endpoint_probe()
 *   SupportedFeatures (IntFlag)           PVS_FEATURE_* bit flags
 *   PhaseNames / PHASENAMES               PVS_PHASE_* / PVS_PHASENAMES[]
 *   VARS_MATCH_* / VAR_UPTIME             PVS_VARS_MATCH_* / PVS_VAR_UPTIME
 *   PVSFCGIClient                         pvs_fcgi_client_*
 *   PVSFirmware                           pvs_firmware_*
 *   PVS                                   pvs_* (opaque pvs_t)
 *   register_updater / get_updaters       pvs_register_updater / pvs_get_updaters
 *   PVSUpdater subclasses                 pvs_updater_class vtables
 *   PVSData / PVSGateway / PVSInverter /  pvs_data_t / pvs_gateway_t / ...
 *     PVSMeter / PVSESS / PVSTransferSwitch
 *   PVSLiveData                           pvs_live_data_t
 *   PVSWebSocket / ConnectionState        pvs_ws_* / pvs_conn_state
 *   float_var / int_var / str_var         pvs_float_var / pvs_int_var / pvs_str_var
 *
 * "async def" functions become blocking calls. The WebSocket client runs on its
 * own background thread, exactly like the asyncio task in the Python version,
 * and listeners are invoked from that thread.
 *
 * Python's `None` for numeric live data is represented as NaN (PVS_NONE);
 * test with PVS_IS_NONE(x).
 */
#ifndef PVS_H
#define PVS_H

#include <stddef.h>
#include <stdint.h>
#include <math.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PVS_VERSION "0.2.9-c1"

/* ------------------------------------------------------------------ */
/* const.py                                                           */
/* ------------------------------------------------------------------ */
#define PVS_VARS_MATCH_INVERTERS       "/sys/devices/inverter/"
#define PVS_VARS_MATCH_METERS          "/sys/devices/meter/"
#define PVS_VARS_MATCH_ESS             "/sys/devices/ess/"
#define PVS_VARS_MATCH_TRANSFER_SWITCH "/sys/devices/transfer_switch/"
#define PVS_VARS_MATCH_INFO            "/sys/info"
#define PVS_VAR_UPTIME                 "/sys/info/uptime"

typedef enum {
    PVS_FEATURE_GATEWAY         = 1,  /* The PVS itself is the gateway */
    PVS_FEATURE_INVERTERS       = 2,  /* PVS reports inverters */
    PVS_FEATURE_METERING        = 4,  /* PVS reports active production meter */
    PVS_FEATURE_ESS             = 8,  /* PVS reports energy storage system */
    PVS_FEATURE_TRANSFER_SWITCH = 16  /* PVS reports transfer switch */
} pvs_feature;

#define PVS_PHASE_1 "L1"
#define PVS_PHASE_2 "L2"
#define PVS_PHASE_3 "L3"
extern const char *const PVS_PHASENAMES[3];

/* ------------------------------------------------------------------ */
/* exceptions.py                                                      */
/* ------------------------------------------------------------------ */
typedef enum {
    PVS_OK = 0,
    PVS_ERR = 1,                /* PVSError (base / "General error")        */
    PVS_ERR_FIRMWARE_CHECK,     /* PVSFirmwareCheckError                    */
    PVS_ERR_AUTHENTICATION,     /* PVSAuthenticationError                   */
    PVS_ERR_PROBE_FAILED,       /* PVSProbeFailed                           */
    PVS_ERR_COMMUNICATION,      /* PVSCommunicationError                    */
    PVS_ERR_DATA_FORMAT,        /* PVSDataFormatError                       */
    PVS_ERR_FCGI_LOGIN,         /* PVSFCGIClientLoginError                  */
    PVS_ERR_FCGI_POST,          /* PVSFCGIClientPostError                   */
    PVS_ERR_KEY,                /* Python KeyError                          */
    PVS_ERR_INDEX,              /* Python IndexError                        */
    PVS_ERR_TYPE,               /* Python TypeError                         */
    PVS_ERR_VALUE,              /* Python ValueError                        */
    PVS_ERR_ATTRIBUTE,          /* Python AttributeError                    */
    PVS_ERR_NOMEM
} pvs_err;

/* Name of the Python exception class an error code corresponds to. */
const char *pvs_err_name(pvs_err e);
/* True for members of ENDPOINT_PROBE_EXCEPTIONS:
 * (PVSDataFormatError, PVSAuthenticationError, PVSProbeFailed,
 *  PVSCommunicationError, KeyError). */
int pvs_err_is_endpoint_probe(pvs_err e);
/* True if `e` "is a" PVSError (i.e. would be caught by `except PVSError`). */
int pvs_err_is_pvs_error(pvs_err e);
/* Message of the last error raised on the calling thread. */
const char *pvs_last_error(void);

/* ------------------------------------------------------------------ */
/* Logging (replaces Python's logging module)                         */
/* ------------------------------------------------------------------ */
typedef enum { PVS_LOG_DEBUG = 10, PVS_LOG_INFO = 20, PVS_LOG_WARNING = 30, PVS_LOG_ERROR = 40 } pvs_log_level;
typedef void (*pvs_log_fn)(pvs_log_level level, const char *logger, const char *msg, void *user);
/* Default handler prints >= INFO to stderr. Pass NULL to restore default. */
void pvs_set_log_handler(pvs_log_fn fn, void *user);
void pvs_set_log_level(pvs_log_level min_level);

/* ------------------------------------------------------------------ */
/* Var dictionaries: the {name: value} dicts used throughout pypvs     */
/* (insertion ordered, like Python dicts; value NULL == None)          */
/* ------------------------------------------------------------------ */
typedef struct { char *name; char *value; } pvs_var;
typedef struct { pvs_var *items; size_t count, cap; } pvs_vars;

void        pvs_vars_init(pvs_vars *v);
void        pvs_vars_free(pvs_vars *v);
/* d[name] = value (replaces in place if present). value may be NULL. */
int         pvs_vars_set(pvs_vars *v, const char *name, const char *value);
/* d.get(name): returns value or NULL; *found tells whether the key exists. */
const char *pvs_vars_get(const pvs_vars *v, const char *name, int *found);
int         pvs_vars_copy(pvs_vars *dst, const pvs_vars *src);
int         pvs_vars_equal(const pvs_vars *a, const pvs_vars *b);

/* models/varserver_coerce.py */
double      pvs_float_var(const pvs_vars *d, const char *key, double default_value);
long long   pvs_int_var(const pvs_vars *d, const char *key, long long default_value);
/* Returns pointer into `d` or `default_value`; never NULL unless default is NULL. */
const char *pvs_str_var(const pvs_vars *d, const char *key, const char *default_value);

/* ------------------------------------------------------------------ */
/* Models                                                             */
/* ------------------------------------------------------------------ */
#define PVS_STR 128

/* models/gateway.py : PVSGateway */
typedef struct {
    char   model[PVS_STR];             /* /sys/info/sys_type (stripped) */
    char   pvs_type[PVS_STR];          /* /sys/info/model (stripped)    */
    char   hardware_version[PVS_STR];  /* f"{pvs_type} {hwrev}"         */
    char   software_version[PVS_STR];  /* /sys/info/sw_rev              */
    double uptime_s;
    char   mac[PVS_STR];
    long long ram_usage_percent;
    long long flash_usage_percent;
    long long cpu_usage_percent;
} pvs_gateway_t;
void pvs_gateway_from_varserver(const pvs_vars *data, pvs_gateway_t *out);

/* models/inverter.py : PVSInverter (Enphase microinverter) */
typedef struct {
    char    serial_number[PVS_STR];
    char    model[PVS_STR];
    int64_t last_report_date;          /* UTC seconds, 0 if unparseable */
    double  last_report_kw;
    double  last_report_voltage_v;
    double  last_report_current_a;
    double  last_report_frequency_hz;
    double  last_report_temperature_c;
    double  lte_kwh;
    double  last_mppt_voltage_v;
    double  last_mppt_current_a;
    double  last_mppt_power_kw;
} pvs_inverter_t;
void pvs_inverter_from_varserver(const pvs_vars *data, pvs_inverter_t *out);

/* models/meter.py : PVSMeter */
typedef struct {
    char    serial_number[PVS_STR];
    char    model[PVS_STR];
    int64_t last_report_date;
    double  power_3ph_kw, voltage_3ph_v, current_3ph_a, freq_hz, lte_3ph_kwh;
    double  ct_scale_factor;
    double  i1_a, i2_a;
    double  neg_lte_kwh, net_lte_kwh;
    double  p1_kw, p2_kw;
    double  pos_lte_kwh;
    double  q3phsum_kvar, s3phsum_kva, tot_pf_ratio;
    double  v12_v, v1n_v, v2n_v;
} pvs_meter_t;
void pvs_meter_from_varserver(const pvs_vars *data, pvs_meter_t *out);

/* models/ess.py : PVSESS (Equinox ESS) */
typedef struct {
    char    serial_number[PVS_STR];
    char    model[PVS_STR];
    int64_t last_report_date;
    double  power_3ph_kw, neg_lte_kwh, pos_lte_kwh, v1n_v, v2n_v;
    char    op_mode[PVS_STR];
    double  soc_val;            /* socVal * 100          */
    double  customer_soc_val;   /* customerSocVal * 100  */
    double  soh_val;            /* sohVal * 100          */
    double  t_invtr_degc, v_batt_v, chrg_limit_pmax_kw, dischrg_lim_pmax_kw;
    double  max_t_batt_cell_degc, min_t_batt_cell_degc;
    double  max_v_batt_cell_v, min_v_batt_cell_v;
} pvs_ess_t;
void pvs_ess_from_varserver(const pvs_vars *data, pvs_ess_t *out);

/* models/transfer_switch.py : PVSTransferSwitch (MIDC) */
typedef struct {
    char    serial_number[PVS_STR];
    char    model[PVS_STR];
    int64_t last_report_date;
    char    mid_state[PVS_STR];
    char    pvd1_state[PVS_STR];
    double  temperature_c, v1n_grid_v, v1n_v, v2n_grid_v, v2n_v, v_supply_v;
} pvs_transfer_switch_t;
void pvs_transfer_switch_from_varserver(const pvs_vars *data, pvs_transfer_switch_t *out);

/* models/pvs.py : PVSData.raw entry.
 * For device classes the value is a list of per-device dicts sorted by index
 * (raw["/sys/devices/inverter/"] = [ {...}, {...} ]); for gateway the value
 * is a single dict (raw["/sys/info"] = {...}) and is_list == 0. */
typedef struct {
    char     *key;
    int       is_list;
    pvs_vars *items;
    int      *indexes;   /* varserver index of each item (list entries) */
    size_t    count;
} pvs_raw_entry;

/* models/pvs.py : PVSData. Device "dicts" are keyed by serial number;
 * arrays here preserve the Python dict's insertion order. */
typedef struct {
    int                    has_gateway;
    pvs_gateway_t          gateway;
    pvs_inverter_t        *inverters;          size_t n_inverters;
    pvs_meter_t           *meters;             size_t n_meters;
    pvs_ess_t             *ess;                size_t n_ess;
    pvs_transfer_switch_t *transfer_switches;  size_t n_transfer_switches;
    pvs_raw_entry         *raw;                size_t n_raw;
} pvs_data_t;

pvs_data_t *pvs_data_new(void);
void        pvs_data_free(pvs_data_t *d);
/* Lookup in raw by key, NULL if absent. */
const pvs_raw_entry *pvs_data_raw_get(const pvs_data_t *d, const char *key);
/* Set raw[key] (takes a deep copy). */
int  pvs_data_raw_set(pvs_data_t *d, const char *key, int is_list,
                      const pvs_vars *items, const int *indexes, size_t count);
/* PVSData.__eq__ on .raw: lets consumers skip dispatch when nothing changed. */
int  pvs_data_raw_equal(const pvs_data_t *a, const pvs_data_t *b);
/* Lookups in the serial-number keyed dicts. */
const pvs_inverter_t *pvs_data_inverter(const pvs_data_t *d, const char *sn);
const pvs_meter_t    *pvs_data_meter(const pvs_data_t *d, const char *sn);

/* models/common.py : CommonProperties */
typedef struct {
    char  **production_fallback_list;
    size_t  n_production_fallback_list;
} pvs_common_properties;
void pvs_common_properties_reset_probe_properties(pvs_common_properties *c);

/* models/livedata.py : PVSLiveData */
#define PVS_NONE (NAN)
#define PVS_IS_NONE(x) (isnan(x))

typedef struct {
    int     has_time;            /* time is None when 0 */
    int64_t time;                /* UTC seconds          */
    double  pv_p, pv_en, net_p, net_en, site_load_p, site_load_en;
    double  ess_en, ess_p, soc, backup_time_remaining;
    int     has_midstate;
    char    midstate[PVS_STR];
} pvs_live_data_t;

typedef enum { PVS_LD_TIMESTAMP, PVS_LD_NUMERIC, PVS_LD_STRING } pvs_ld_type;
typedef struct { const char *ws_field, *var_path, *attr_name; pvs_ld_type type; } pvs_livedata_field;
/* LIVEDATA_FIELD_DEFINITIONS */
extern const pvs_livedata_field PVS_LIVEDATA_FIELD_DEFINITIONS[];
extern const size_t PVS_LIVEDATA_FIELD_COUNT;

/* Initialize every field to None. */
void pvs_live_data_init(pvs_live_data_t *ld);
/* PVSLiveData.from_varserver(dict) */
void pvs_live_data_from_varserver(const pvs_vars *data, pvs_live_data_t *out);
/* PVSLiveData.get(var_name). Returns 0 (None) when the path is unknown or
 * the value is None, otherwise 1 and fills exactly one of the out params
 * according to *type. */
typedef struct { pvs_ld_type type; double num; int64_t ts; const char *str; } pvs_ld_value;
int  pvs_live_data_get(const pvs_live_data_t *ld, const char *var_name, pvs_ld_value *out);
/* _parse_numeric / _parse_timestamp helpers (string inputs; NULL == None). */
double pvs_live_data_parse_numeric(const char *value);
int    pvs_live_data_parse_timestamp(const char *value, int64_t *out_seconds);

/* ------------------------------------------------------------------ */
/* pvs_fcgi.py : PVSFCGIClient                                        */
/* ------------------------------------------------------------------ */
typedef struct pvs_json pvs_json;   /* parsed JSON value (see pvs_json_*) */

typedef struct pvs_fcgi_client pvs_fcgi_client;
pvs_fcgi_client *pvs_fcgi_client_new(const char *auth_user, const char *auth_password);
void        pvs_fcgi_client_free(pvs_fcgi_client *c);
void        pvs_fcgi_client_set_pvs_url(pvs_fcgi_client *c, const char *url);
const char *pvs_fcgi_client_get_pvs_url(const pvs_fcgi_client *c);
void        pvs_fcgi_client_set_auth_user(pvs_fcgi_client *c, const char *user);
void        pvs_fcgi_client_set_auth_password(pvs_fcgi_client *c, const char *password);
/* set_pvs_details({"serial": ...}); PVS_ERR_VALUE if serial is NULL. */
pvs_err     pvs_fcgi_client_set_pvs_details(pvs_fcgi_client *c, const char *serial);
pvs_err     pvs_fcgi_client_login_basic(pvs_fcgi_client *c);
/* login(headers): `headers` is a CRLF separated header block or NULL. */
pvs_err     pvs_fcgi_client_login(pvs_fcgi_client *c, const char *headers);
/* execute_post_request(endpoint, params). params is a pvs_vars "dict";
 * the body is "".join(f"{k}={v}") exactly as in Python. Lazy login + one
 * retry on 400/401/500. On success *out is the parsed JSON response
 * (free with pvs_json_free). */
pvs_err     pvs_fcgi_client_execute_post_request(pvs_fcgi_client *c, const char *endpoint,
                                                 const pvs_vars *params, pvs_json **out);
/* Current session cookies as a "k=v; k2=v2" string (empty if not logged in). */
const char *pvs_fcgi_client_cookies(const pvs_fcgi_client *c);

/* ------------------------------------------------------------------ */
/* firmware.py : PVSFirmware                                          */
/* ------------------------------------------------------------------ */
typedef pvs_err (*pvs_request_var_fn)(void *ctx, const char *name, char **out_value);
typedef pvs_err (*pvs_request_vars_fn)(void *ctx, const char *match, pvs_vars *out);

typedef struct {
    pvs_request_var_fn request_var;
    void *ctx;
    char *serial_number, *ssid, *lmac;
} pvs_firmware;
void    pvs_firmware_init(pvs_firmware *fw, pvs_request_var_fn request_var, void *ctx);
void    pvs_firmware_free(pvs_firmware *fw);
pvs_err pvs_firmware_setup(pvs_firmware *fw);
const char *pvs_firmware_serial(const pvs_firmware *fw);
const char *pvs_firmware_ssid(const pvs_firmware *fw);
const char *pvs_firmware_lmac(const pvs_firmware *fw);

/* ------------------------------------------------------------------ */
/* updaters (*.py)                                                     */
/* ------------------------------------------------------------------ */
typedef struct pvs_updater pvs_updater;
typedef struct {
    const char *name;
    /* probe(discovered_features) -> SupportedFeatures | None.
     * Set *out_features = 0 for None. Return non-OK to raise. */
    pvs_err (*probe)(pvs_updater *self, unsigned discovered_features, unsigned *out_features);
    /* update(pvs_data) */
    pvs_err (*update)(pvs_updater *self, pvs_data_t *data);
    /* optional destructor for `user` */
    void    (*destroy)(pvs_updater *self);
} pvs_updater_class;

struct pvs_updater {
    const pvs_updater_class *klass;
    pvs_request_var_fn  request_var;
    pvs_request_vars_fn request_vars;
    void               *request_ctx;
    pvs_common_properties *common_properties;
    unsigned            supported_features;
    void               *user;   /* free for custom updaters */
};

extern const pvs_updater_class PVS_GATEWAY_UPDATER;
extern const pvs_updater_class PVS_PRODUCTION_INVERTERS_UPDATER;
extern const pvs_updater_class PVS_PRODUCTION_METERS_UPDATER;
extern const pvs_updater_class PVS_ESS_UPDATER;
extern const pvs_updater_class PVS_TRANSFER_SWITCH_UPDATER;

/* register_updater(): appends; returns a handle for pvs_unregister_updater
 * (the Python version returns a remover closure). */
int  pvs_register_updater(const pvs_updater_class *klass);
void pvs_unregister_updater(const pvs_updater_class *klass);
/* get_updaters(): array of registered classes, count in *n. */
const pvs_updater_class *const *pvs_get_updaters(size_t *n);

/* Shared helper used by the four match-based updaters: group a flat
 * {"/sys/devices/<cls>/<idx>/<param>": value} dict into per-device dicts
 * sorted by idx. Returns PVS_ERR_VALUE / PVS_ERR_INDEX like Python's int()
 * and parts[5] would. */
pvs_err pvs_group_device_vars(const pvs_vars *flat, pvs_vars **out_items,
                              int **out_indexes, size_t *out_count);

/* ------------------------------------------------------------------ */
/* pvs.py : PVS                                                       */
/* ------------------------------------------------------------------ */
typedef struct pvs pvs_t;

/* PVS(session, host=None, user="ssm_owner", password=None).
 * user NULL -> "ssm_owner". */
pvs_t      *pvs_new(const char *host, const char *user, const char *password);
void        pvs_free(pvs_t *p);

void        pvs_update_clients(pvs_t *p);
const char *pvs_host(const pvs_t *p);
void        pvs_set_host(pvs_t *p, const char *host);
pvs_fcgi_client *pvs_get_fcgi_client(pvs_t *p);

pvs_err     pvs_get_varserver(pvs_t *p, const char *endpoint, const pvs_vars *params, pvs_json **out);
/* getVarserverVar(varname) -> str (malloc'd, caller frees) */
pvs_err     pvs_get_varserver_var(pvs_t *p, const char *varname, char **out_value);
/* getVarserverVars(match) -> dict */
pvs_err     pvs_get_varserver_vars(pvs_t *p, const char *match, pvs_vars *out);

pvs_err     pvs_discover(pvs_t *p);
/* setup(auth_password=None) */
pvs_err     pvs_setup(pvs_t *p, const char *auth_password);
/* generate_client_reference_id(). pypvs references an attribute
 * (_token_secret) it never defines, so it always raises AttributeError;
 * here you may set it with pvs_set_token_secret(). Result is malloc'd. */
void        pvs_set_token_secret(pvs_t *p, const char *secret);
pvs_err     pvs_generate_client_reference_id(pvs_t *p, char **out);
pvs_err     pvs_validate(pvs_t *p);   /* returns PVS_OK == True */
pvs_err     pvs_probe(pvs_t *p);
/* update() -> PVSData. On success *out is owned by the PVS object
 * (same as self.data) and stays valid until the next update/free. */
pvs_err     pvs_update(pvs_t *p, const pvs_data_t **out);
const pvs_data_t *pvs_data(const pvs_t *p);

const char *pvs_serial_number(const pvs_t *p);
const pvs_firmware *pvs_get_firmware(const pvs_t *p);

/* Not in pypvs (src/pvs_find.c): look for PVSs on this computer's local networks (each private
 * /24, at most 4, plus 172.27.153.1). Fills up to `max` of `out` with the address and serial
 * number of each PVS found and returns how many; *devices (if given) is how many devices
 * answered on HTTPS. Takes a few seconds; call from a background thread. On Windows, Winsock
 * must be started (WSAStartup). */
typedef struct { char host[64]; char serial[64]; } pvs_found;
int         pvs_find_on_network(pvs_found *out, int max, int *devices);
/* supported_features; returns -1 if probe() was never run (Python asserts) */
int         pvs_supported_features(const pvs_t *p);

pvs_err     pvs_enable_telemetry_websocket(pvs_t *p);

/* ------------------------------------------------------------------ */
/* libpvs extension (NOT part of pypvs): legacy device list           */
/*                                                                    */
/* GET /cgi-bin/dl_cgi/devices/list returns every device the PVS has  */
/* commissioned, including microinverters that have not sent a      */
/* measurement. pypvs only reads /sys/devices/<class>/..., which      */
/* lists a device only once it has reported data, so silent or failed */
/* inverters are invisible to it.                                     */
/* ------------------------------------------------------------------ */
typedef struct {
    char    serial[PVS_STR];
    char    device_type[PVS_STR];   /* "PVS", "Power Meter", "Inverter", ... */
    char    type[PVS_STR];          /* e.g. "SOLARBRIDGE", "PVS5-METER-P"   */
    char    model[PVS_STR];         /* e.g. "AC_Module_Type_D"              */
    char    panel[PVS_STR];         /* panel model, e.g. "SPR-X21-345-D-AC" */
    char    descr[PVS_STR];
    char    state[PVS_STR];         /* "working" / "error" (inverters show  */
    char    state_descr[PVS_STR];   /*  "error" at night: no sun, no power) */
    char    sw_version[PVS_STR];
    char    hw_version[PVS_STR];
    int     has_data;               /* DATATIME present = has reported since the PVS started */
    int64_t data_time;              /* DATATIME as UTC seconds (0 if none)  */
    double  lifetime_kwh;           /* ltea_3phsum_kwh (NaN if absent)      */
    double  power_kw;               /* p_3phsum_kw     (NaN if absent)      */
    pvs_vars fields;                /* every field exactly as the PVS sent  */
} pvs_device_t;

typedef struct { pvs_device_t *items; size_t count; } pvs_device_list;

/* Fetch the device list (logs in / retries like every other request). */
pvs_err pvs_get_device_list(pvs_t *p, pvs_device_list *out);
void    pvs_device_list_free(pvs_device_list *l);
/* Low-level authenticated GET of any endpoint (e.g. "/cgi-bin/dl_cgi/supervisor/info"). */
pvs_err pvs_fcgi_client_execute_get_request(pvs_fcgi_client *c, const char *endpoint, pvs_json **out);
pvs_err pvs_get_dl_cgi(pvs_t *p, const char *endpoint, pvs_json **out);

/* ------------------------------------------------------------------ */
/* pvs_websocket.py : PVSWebSocket                                    */
/* ------------------------------------------------------------------ */
typedef enum { PVS_WS_DISCONNECTED = 0, PVS_WS_CONNECTING, PVS_WS_CONNECTED } pvs_conn_state;
const char *pvs_conn_state_str(pvs_conn_state s); /* "disconnected"... */

typedef struct pvs_websocket pvs_websocket;
/* Called on the websocket thread with the set of changed var paths. */
typedef void (*pvs_live_data_cb)(const char *const *changed_vars, size_t n, void *user);
typedef void (*pvs_state_cb)(pvs_conn_state state, void *user);
typedef pvs_err (*pvs_enable_cb)(void *user);

pvs_websocket *pvs_ws_new(const char *host, int port, pvs_enable_cb enable_callback, void *enable_user);
void           pvs_ws_free(pvs_websocket *ws);   /* disconnects first */
/* PVS.get_websocket(port=9002): pre-wired with enable_telemetry_websocket */
pvs_websocket *pvs_get_websocket(pvs_t *p, int port);

/* Copies current live data; returns 0 if live_data is None. */
int            pvs_ws_live_data(pvs_websocket *ws, pvs_live_data_t *out);
int            pvs_ws_is_connected(pvs_websocket *ws);
pvs_conn_state pvs_ws_state(pvs_websocket *ws);
/* add_listener / add_state_listener return an id; pass it to the matching
 * remove function (Python returns a remover callable). */
int            pvs_ws_add_listener(pvs_websocket *ws, pvs_live_data_cb cb, void *user);
void           pvs_ws_remove_listener(pvs_websocket *ws, int id);
int            pvs_ws_add_state_listener(pvs_websocket *ws, pvs_state_cb cb, void *user);
void           pvs_ws_remove_state_listener(pvs_websocket *ws, int id);
pvs_err        pvs_ws_connect(pvs_websocket *ws);
pvs_err        pvs_ws_disconnect(pvs_websocket *ws);
/* Not in pypvs: connect to `host` from the next (re)connection on, as when the PVS's
 * address changed. */
void           pvs_ws_set_host(pvs_websocket *ws, const char *host);

/* ------------------------------------------------------------------ */
/* Utility: parse "YYYY-MM-DDTHH:MM:SSZ" (the msmtEps format) to UTC
 * seconds. Returns 0 on success. */
int pvs_parse_iso_utc(const char *s, int64_t *out);

/* ------------------------------------------------------------------ */
/* Minimal JSON DOM (used for raw responses)                          */
/* ------------------------------------------------------------------ */
typedef enum { PVS_JSON_NULL, PVS_JSON_BOOL, PVS_JSON_NUMBER, PVS_JSON_STRING,
               PVS_JSON_ARRAY, PVS_JSON_OBJECT } pvs_json_type;
struct pvs_json {
    pvs_json_type type;
    int     boolean;
    double  number;
    char   *string;      /* STRING value, or raw literal text for NUMBER */
    char  **keys;        /* OBJECT keys */
    pvs_json **items;    /* ARRAY items / OBJECT values */
    size_t  count;
};
pvs_json       *pvs_json_parse(const char *text, size_t len);
void            pvs_json_free(pvs_json *j);
const pvs_json *pvs_json_get(const pvs_json *obj, const char *key);  /* NULL if missing */
const pvs_json *pvs_json_at(const pvs_json *arr, size_t i);
/* str(value) as Python would print it (None -> NULL). Caller frees. */
char           *pvs_json_to_pystr(const pvs_json *j);

#ifdef __cplusplus
}
#endif
#endif /* PVS_H */
