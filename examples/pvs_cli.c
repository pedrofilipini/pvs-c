/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* pvs-cli: command line front-end for libpvs (and a usage example).
 *
 *   pvs-cli [-h host] [-u user] [-p password] <command> [args]
 *
 * Commands
 *   info              serial, ssid, MAC (no login needed)
 *   features          run probe() and print supported features
 *   update            run update() and print every device with all fields
 *   var  <name>       getVarserverVar(name), e.g. /sys/info/uptime
 *   vars <match>      getVarserverVars(match), e.g. /sys/devices/inverter/
 *   ws   [seconds]    stream live data from the telemetry websocket
 *   json <match>      like vars but prints a JSON object
 *
 * Environment variables PVS_HOST / PVS_USER / PVS_PASSWORD are used as
 * defaults. If no password is given the last 5 characters of the PVS serial
 * number are used (that is the factory default per SunStrong's LocalAPI doc).
 */
#include "pvs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "compat.h"

static void die(pvs_err e, const char *what)
{
    fprintf(stderr, "%s failed: %s: %s\n", what, pvs_err_name(e), pvs_last_error());
    exit(1);
}

static const char *ts(int64_t t, char *buf)
{
    time_t tt = (time_t)t;
    struct tm tmv;
    pvs_gmtime(tt, &tmv);
    strftime(buf, 32, "%Y-%m-%d %H:%M:%SZ", &tmv);
    return buf;
}

static void json_str(const char *s)
{
    putchar('"');
    for (; s && *s; s++) {
        if (*s == '"' || *s == '\\') printf("\\%c", *s);
        else if ((unsigned char)*s < 0x20) printf("\\u%04x", *s);
        else putchar(*s);
    }
    putchar('"');
}

static void on_live(const char *const *changed, size_t n, void *user)
{
    pvs_websocket *ws = user;
    pvs_live_data_t ld;
    char b[32];
    if (!pvs_ws_live_data(ws, &ld)) return;
    printf("%s  pv=%.3f kW  net=%.3f kW  load=%.3f kW  pv_en=%.2f kWh  (%zu changed)\n",
           ld.has_time ? ts(ld.time, b) : "-", ld.pv_p, ld.net_p, ld.site_load_p, ld.pv_en, n);
    (void)changed;
    fflush(stdout);
}

static void on_state(pvs_conn_state s, void *user) { (void)user; fprintf(stderr, "[websocket %s]\n", pvs_conn_state_str(s)); }

int main(int argc, char **argv)
{
    const char *host = getenv("PVS_HOST"), *user = getenv("PVS_USER"), *pw = getenv("PVS_PASSWORD");
    int i = 1;
    while (i < argc && argv[i][0] == '-') {
        if (!strcmp(argv[i], "-v")) { pvs_set_log_level(PVS_LOG_DEBUG); i++; continue; }
        if (i + 1 >= argc) break;
        if (!strcmp(argv[i], "-h")) host = argv[i + 1];
        else if (!strcmp(argv[i], "-u")) user = argv[i + 1];
        else if (!strcmp(argv[i], "-p")) pw = argv[i + 1];
        i += 2;
    }
    if (!host || i >= argc) {
        fprintf(stderr, "usage: pvs-cli [-v] -h <host> [-u user] [-p password] info|features|update|var <name>|vars <match>|json <match>|ws [seconds]\n");
        return 2;
    }
    const char *cmd = argv[i], *arg = i + 1 < argc ? argv[i + 1] : NULL;

    pvs_t *p = pvs_new(host, user, pw);
    pvs_err e;

    /* discover(): reads /sys/info/serialnum, ssid, lmac (public vars) */
    if ((e = pvs_discover(p))) die(e, "discover");
    if (!strcmp(cmd, "info")) {
        const pvs_firmware *fw = pvs_get_firmware(p);
        printf("serial: %s\nssid:   %s\nlmac:   %s\n", fw->serial_number, fw->ssid, fw->lmac);
        return 0;
    }
    char derived[8] = "";
    if (!pw) {
        const char *sn = pvs_serial_number(p);
        size_t l = strlen(sn);
        strncpy(derived, l >= 5 ? sn + l - 5 : sn, 5);
        derived[5] = 0;
        pw = derived;
    }
    if ((e = pvs_setup(p, pw))) die(e, "setup");

    if (!strcmp(cmd, "var") && arg) {
        char *v;
        if ((e = pvs_get_varserver_var(p, arg, &v))) die(e, "getVarserverVar");
        printf("%s\n", v ? v : "None");
        free(v);
    } else if ((!strcmp(cmd, "vars") || !strcmp(cmd, "json")) && arg) {
        pvs_vars v;
        if ((e = pvs_get_varserver_vars(p, arg, &v))) die(e, "getVarserverVars");
        int js = !strcmp(cmd, "json");
        if (js) printf("{\n");
        for (size_t k = 0; k < v.count; k++) {
            if (js) { printf("  "); json_str(v.items[k].name); printf(": "); json_str(v.items[k].value); printf("%s\n", k + 1 < v.count ? "," : ""); }
            else printf("%s = %s\n", v.items[k].name, v.items[k].value ? v.items[k].value : "None");
        }
        if (js) printf("}\n");
        else fprintf(stderr, "(%zu vars)\n", v.count);
        pvs_vars_free(&v);
    } else if (!strcmp(cmd, "devices") || !strcmp(cmd, "devices-raw")) {
        /* libpvs extension: every device the PVS has commissioned, from the
         * legacy dl_cgi device list - including inverters that never report */
        pvs_device_list l;
        char b[32];
        if ((e = pvs_get_device_list(p, &l))) die(e, "device list");
        int raw = !strcmp(cmd, "devices-raw");
        size_t n_inv = 0, n_silent = 0;
        printf("%-20s %-12s %-18s %-18s %-8s %-21s %10s\n", "serial", "type", "model", "panel", "state", "last data", "lte kWh");
        for (size_t k = 0; k < l.count; k++) {
            const pvs_device_t *d = &l.items[k];
            if (!strcmp(d->device_type, "Inverter")) { n_inv++; if (!d->has_data) n_silent++; }
            char lte[32] = "-";
            if (!PVS_IS_NONE(d->lifetime_kwh)) snprintf(lte, sizeof lte, "%.3f", d->lifetime_kwh);
            printf("%-20s %-12s %-18s %-18s %-8s %-21s %10s\n", d->serial, d->device_type, d->model, d->panel, d->state,
                   d->has_data ? ts(d->data_time, b) : "NO DATA SINCE BOOT", lte);
            if (raw)
                for (size_t f = 0; f < d->fields.count; f++)
                    printf("      %s = %s\n", d->fields.items[f].name, d->fields.items[f].value ? d->fields.items[f].value : "None");
        }
        printf("\n%zu inverters registered, %zu have no data since the PVS started\n", n_inv, n_silent);
        pvs_device_list_free(&l);
    } else if (!strcmp(cmd, "update-json")) {
        /* update() as JSON using pypvs's dataclass field names (for parity tests) */
        const pvs_data_t *d;
        if ((e = pvs_update(p, &d))) die(e, "update");
#define N(obj, f) printf("\"" #f "\": %.17g, ", (double)(obj)->f)
#define T(obj, f) printf("\"" #f "\": "), json_str((obj)->f), printf(", ")
        const pvs_gateway_t *g = &d->gateway;
        printf("{\"gateway\": {");
        T(g, model); T(g, pvs_type); T(g, hardware_version); T(g, software_version); N(g, uptime_s); T(g, mac);
        N(g, ram_usage_percent); N(g, flash_usage_percent); N(g, cpu_usage_percent);
        printf("\"_\": 0}, \"inverters\": {");
        for (size_t k = 0; k < d->n_inverters; k++) {
            const pvs_inverter_t *v = &d->inverters[k];
            printf("%s", k ? ", " : ""); json_str(v->serial_number); printf(": {");
            T(v, serial_number); T(v, model); N(v, last_report_date); N(v, last_report_kw); N(v, last_report_voltage_v);
            N(v, last_report_current_a); N(v, last_report_frequency_hz); N(v, last_report_temperature_c); N(v, lte_kwh);
            N(v, last_mppt_voltage_v); N(v, last_mppt_current_a); N(v, last_mppt_power_kw);
            printf("\"_\": 0}");
        }
        printf("}, \"meters\": {");
        for (size_t k = 0; k < d->n_meters; k++) {
            const pvs_meter_t *m = &d->meters[k];
            printf("%s", k ? ", " : ""); json_str(m->serial_number); printf(": {");
            T(m, serial_number); T(m, model); N(m, last_report_date); N(m, power_3ph_kw); N(m, voltage_3ph_v);
            N(m, current_3ph_a); N(m, freq_hz); N(m, lte_3ph_kwh); N(m, ct_scale_factor); N(m, i1_a); N(m, i2_a);
            N(m, neg_lte_kwh); N(m, net_lte_kwh); N(m, p1_kw); N(m, p2_kw); N(m, pos_lte_kwh); N(m, q3phsum_kvar);
            N(m, s3phsum_kva); N(m, tot_pf_ratio); N(m, v12_v); N(m, v1n_v); N(m, v2n_v);
            printf("\"_\": 0}");
        }
        printf("}, \"n_ess\": %zu, \"n_transfer_switches\": %zu}\n", d->n_ess, d->n_transfer_switches);
#undef N
#undef T
    } else if (!strcmp(cmd, "features")) {
        if ((e = pvs_probe(p))) die(e, "probe");
        int f = pvs_supported_features(p);
        printf("supported_features = %d:%s%s%s%s%s\n", f, f & PVS_FEATURE_GATEWAY ? " GATEWAY" : "",
               f & PVS_FEATURE_INVERTERS ? " INVERTERS" : "", f & PVS_FEATURE_METERING ? " METERING" : "",
               f & PVS_FEATURE_ESS ? " ESS" : "", f & PVS_FEATURE_TRANSFER_SWITCH ? " TRANSFER_SWITCH" : "");
    } else if (!strcmp(cmd, "update")) {
        const pvs_data_t *d;
        char b[32];
        if ((e = pvs_update(p, &d))) die(e, "update");
        if (d->has_gateway) {
            const pvs_gateway_t *g = &d->gateway;
            printf("GATEWAY model=%s pvs_type=%s hw=%s sw=%s uptime=%.0fs mac=%s ram=%lld%% flash=%lld%% cpu=%lld%%\n",
                   g->model, g->pvs_type, g->hardware_version, g->software_version, g->uptime_s, g->mac,
                   g->ram_usage_percent, g->flash_usage_percent, g->cpu_usage_percent);
        }
        printf("\nINVERTERS (%zu)\n", d->n_inverters);
        printf("  %-16s %-17s %-21s %8s %7s %7s %6s %6s %10s %7s %7s %8s\n", "serial", "model", "last report",
               "AC kW", "AC V", "AC A", "Hz", "degC", "lte kWh", "DC V", "DC A", "DC kW");
        for (size_t k = 0; k < d->n_inverters; k++) {
            const pvs_inverter_t *v = &d->inverters[k];
            printf("  %-16s %-17s %-21s %8.4f %7.2f %7.3f %6.2f %6.1f %10.3f %7.2f %7.3f %8.4f\n", v->serial_number,
                   v->model, ts(v->last_report_date, b), v->last_report_kw, v->last_report_voltage_v,
                   v->last_report_current_a, v->last_report_frequency_hz, v->last_report_temperature_c, v->lte_kwh,
                   v->last_mppt_voltage_v, v->last_mppt_current_a, v->last_mppt_power_kw);
        }
        printf("\nMETERS (%zu)\n", d->n_meters);
        for (size_t k = 0; k < d->n_meters; k++) {
            const pvs_meter_t *m = &d->meters[k];
            printf("  %s %s %s\n    p=%.4f kW (L1 %.4f, L2 %.4f) q=%.4f kvar s=%.4f kVA pf=%.3f f=%.3f Hz ct=%.0f\n"
                   "    v12=%.2f v1n=%.2f v2n=%.2f vavg=%.2f  i1=%.3f i2=%.3f iavg=%.3f\n"
                   "    lte=%.3f net=%.3f pos=%.3f neg=%.3f kWh\n",
                   m->serial_number, m->model, ts(m->last_report_date, b), m->power_3ph_kw, m->p1_kw, m->p2_kw,
                   m->q3phsum_kvar, m->s3phsum_kva, m->tot_pf_ratio, m->freq_hz, m->ct_scale_factor, m->v12_v,
                   m->v1n_v, m->v2n_v, m->voltage_3ph_v, m->i1_a, m->i2_a, m->current_3ph_a, m->lte_3ph_kwh,
                   m->net_lte_kwh, m->pos_lte_kwh, m->neg_lte_kwh);
        }
        printf("\nESS (%zu)\n", d->n_ess);
        for (size_t k = 0; k < d->n_ess; k++) {
            const pvs_ess_t *s = &d->ess[k];
            printf("  %s %s mode=%s soc=%.1f%% soh=%.1f%% p=%.3f kW vbatt=%.2f\n", s->serial_number, s->model,
                   s->op_mode, s->soc_val, s->soh_val, s->power_3ph_kw, s->v_batt_v);
        }
        printf("\nTRANSFER SWITCHES (%zu)\n", d->n_transfer_switches);
        for (size_t k = 0; k < d->n_transfer_switches; k++) {
            const pvs_transfer_switch_t *t = &d->transfer_switches[k];
            printf("  %s %s mid=%s pvd1=%s t=%.1f\n", t->serial_number, t->model, t->mid_state, t->pvd1_state,
                   t->temperature_c);
        }
    } else if (!strcmp(cmd, "ws")) {
        int secs = arg ? atoi(arg) : 30;
        pvs_websocket *ws = pvs_get_websocket(p, 9002);
        pvs_ws_add_listener(ws, on_live, ws);
        pvs_ws_add_state_listener(ws, on_state, NULL);
        pvs_ws_connect(ws);
        pvs_sleep_ms((long)secs * 1000);
        pvs_ws_free(ws);
    } else {
        fprintf(stderr, "unknown command %s\n", cmd);
        return 2;
    }
    pvs_free(p);
    return 0;
}
