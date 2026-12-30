/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Offline unit tests for libpvs: checks that the Python semantics pypvs
 * relies on (float()/int() coercion, dict grouping, strptime, livedata
 * parsing, json str()) are reproduced exactly. No PVS needed.
 *
 *   build\test_unit.exe      -> prints PASS/FAIL per check, exit code 0 if all pass */
#include "pvs.h"
#include "pvsapp_prices.inc"     /* pvsapp's electricity prices: only calculation */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails, checks;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static pvs_vars mk(const char *const *kv)
{
    pvs_vars v;
    pvs_vars_init(&v);
    for (; kv[0]; kv += 2) pvs_vars_set(&v, kv[0], kv[1]);
    return v;
}

int main(void)
{
    /* --- varserver_coerce.float_var / int_var / str_var --- */
    const char *kv[] = { "a", "1.5", "b", " 2 ", "c", "abc", "d", "1e3", "e", "nan", "f", "7.9", "g", "1_000", "h", "0x10", NULL };
    pvs_vars v = mk(kv);
    pvs_vars_set(&v, "none", NULL);
    CHECK(pvs_float_var(&v, "a", 0) == 1.5, "float '1.5'");
    CHECK(pvs_float_var(&v, "b", 0) == 2.0, "float ' 2 ' (whitespace ok)");
    CHECK(pvs_float_var(&v, "c", -1) == -1, "float 'abc' -> default");
    CHECK(pvs_float_var(&v, "d", 0) == 1000, "float '1e3'");
    CHECK(PVS_IS_NONE(pvs_float_var(&v, "e", 0)), "float('nan') is nan like Python");
    CHECK(pvs_float_var(&v, "g", 0) == 1000, "float '1_000' (Python allows underscores)");
    CHECK(pvs_float_var(&v, "h", -1) == -1, "float '0x10' -> default (Python rejects hex)");
    CHECK(pvs_float_var(&v, "missing", 3) == 3, "missing -> default");
    CHECK(pvs_float_var(&v, "none", 4) == 4, "None -> default");
    CHECK(pvs_int_var(&v, "b", 0) == 2, "int ' 2 '");
    CHECK(pvs_int_var(&v, "f", -1) == -1, "int('7.9') -> ValueError -> default");
    CHECK(!strcmp(pvs_str_var(&v, "c", ""), "abc"), "str_var");
    CHECK(!strcmp(pvs_str_var(&v, "none", "dflt"), "dflt"), "str_var None -> default");
    pvs_vars_free(&v);

    /* --- strptime("%Y-%m-%dT%H:%M:%SZ") --- */
    int64_t t;
    CHECK(!pvs_parse_iso_utc("2026-11-29T23:20:00Z", &t) && t == 1795994400, "iso parse (got %lld)", (long long)t);
    CHECK(!pvs_parse_iso_utc("1970-01-01T00:00:00Z", &t) && t == 0, "epoch");
    CHECK(pvs_parse_iso_utc("2026-02-30T00:00:00Z", &t) != 0, "invalid date rejected");
    CHECK(pvs_parse_iso_utc("2026-11-29 23:20:00", &t) != 0, "wrong format rejected");

    /* --- inverter model --- */
    const char *ikv[] = { "sn", "450000000000001", "prodMdlNm", "AC_Module_Type_D", "msmtEps", "2026-11-29T23:20:00Z",
                          "p3phsumKw", "0.003576", "ltea3phsumKwh", "3790.219482", "vMppt1V", "56.39", "tHtsnkDegc", "bad", NULL };
    v = mk(ikv);
    pvs_inverter_t inv;
    pvs_inverter_from_varserver(&v, &inv);
    CHECK(!strcmp(inv.serial_number, "450000000000001") && inv.last_report_date == 1795994400, "inverter sn/date");
    CHECK(inv.last_report_kw == 0.003576 && inv.lte_kwh == 3790.219482, "inverter numbers");
    CHECK(inv.last_report_temperature_c == 0.0, "bad float -> 0.0 default");
    pvs_vars_free(&v);

    /* --- gateway model: strip + hardware_version --- */
    const char *gkv[] = { "/sys/info/model", " PVS6 ", "/sys/info/hwrev", "6.03\n", "/sys/info/ram_usage", "7", NULL };
    v = mk(gkv);
    pvs_gateway_t gw;
    pvs_gateway_from_varserver(&v, &gw);
    CHECK(!strcmp(gw.hardware_version, "PVS6 6.03"), "hardware_version '%s'", gw.hardware_version);
    CHECK(gw.ram_usage_percent == 7 && gw.cpu_usage_percent == 0, "gateway ints");
    pvs_vars_free(&v);

    /* --- ESS scaling --- */
    const char *ekv[] = { "sn", "E1", "socVal", "0.85", "sohVal", "0.97", NULL };
    v = mk(ekv);
    pvs_ess_t ess;
    pvs_ess_from_varserver(&v, &ess);
    CHECK(ess.soc_val > 84.99 && ess.soc_val < 85.01 && ess.soh_val > 96.99, "ESS soc/soh * 100");
    pvs_vars_free(&v);

    /* --- grouping (updaters) --- */
    const char *dkv[] = { "/sys/devices/inverter/10/sn", "B", "/sys/devices/inverter/2/sn", "A",
                          "/sys/devices/inverter/2/freqHz", "60", "/sys/foo", "x", NULL };
    v = mk(dkv);
    pvs_vars *items;
    int *idx;
    size_t n;
    CHECK(pvs_group_device_vars(&v, &items, &idx, &n) == PVS_OK && n == 2, "group ok");
    CHECK(idx[0] == 2 && idx[1] == 10, "sorted numerically (2 before 10)");
    CHECK(!strcmp(pvs_str_var(&items[0], "sn", ""), "A") && !strcmp(pvs_str_var(&items[0], "freqHz", ""), "60"), "grouped params");
    for (size_t i = 0; i < n; i++) pvs_vars_free(&items[i]);
    free(items); free(idx);
    pvs_vars_free(&v);
    const char *bad1[] = { "/sys/devices/inverter/x/sn", "A", NULL };
    v = mk(bad1);
    CHECK(pvs_group_device_vars(&v, &items, &idx, &n) == PVS_ERR_VALUE, "int('x') -> ValueError");
    pvs_vars_free(&v);
    const char *bad2[] = { "/sys/devices/inverter/0", "A", NULL };
    v = mk(bad2);
    CHECK(pvs_group_device_vars(&v, &items, &idx, &n) == PVS_ERR_INDEX, "parts[5] missing -> IndexError");
    pvs_vars_free(&v);

    /* --- livedata parsing --- */
    CHECK(PVS_IS_NONE(pvs_live_data_parse_numeric("nan")) && PVS_IS_NONE(pvs_live_data_parse_numeric("NULL")) &&
          PVS_IS_NONE(pvs_live_data_parse_numeric("")), "nan/null/'' -> None");
    CHECK(pvs_live_data_parse_numeric("0.25") == 0.25, "numeric");
    CHECK(pvs_live_data_parse_timestamp("1796004444", &t) && t == 1796004444, "seconds timestamp");
    CHECK(pvs_live_data_parse_timestamp("1796004444000", &t) && t == 1796004444, "milliseconds timestamp");
    CHECK(!pvs_live_data_parse_timestamp("-5", &t), "negative -> None");
    CHECK(!pvs_live_data_parse_timestamp("17.5", &t), "int('17.5') -> None");
    const char *lkv[] = { "/sys/livedata/pv_p", "1.5", "/sys/livedata/soc", "nan", "/sys/livedata/midstate", "0", NULL };
    v = mk(lkv);
    pvs_live_data_t ld;
    pvs_live_data_from_varserver(&v, &ld);
    pvs_ld_value lv;
    CHECK(pvs_live_data_get(&ld, "/sys/livedata/pv_p", &lv) && lv.num == 1.5, "get pv_p");
    CHECK(!pvs_live_data_get(&ld, "/sys/livedata/soc", &lv), "soc None");
    CHECK(pvs_live_data_get(&ld, "/sys/livedata/midstate", &lv) && !strcmp(lv.str, "0"), "midstate string");
    CHECK(!pvs_live_data_get(&ld, "/sys/unknown", &lv), "unknown path -> None");
    pvs_vars_free(&v);

    /* --- JSON & Python str() --- */
    const char *js = "{\"values\":[{\"name\":\"a\",\"value\":\"x\\u00e9\"},{\"name\":\"b\",\"value\":3},"
                     "{\"name\":\"c\",\"value\":2.50},{\"name\":\"d\",\"value\":true},{\"name\":\"e\",\"value\":null}],\"count\":5}";
    pvs_json *j = pvs_json_parse(js, strlen(js));
    CHECK(j != NULL, "json parse");
    const pvs_json *vals = pvs_json_get(j, "values");
    char *s;
    s = pvs_json_to_pystr(pvs_json_get(pvs_json_at(vals, 0), "value")); CHECK(!strcmp(s, "x\xc3\xa9"), "unicode escape"); free(s);
    s = pvs_json_to_pystr(pvs_json_get(pvs_json_at(vals, 1), "value")); CHECK(!strcmp(s, "3"), "int str"); free(s);
    s = pvs_json_to_pystr(pvs_json_get(pvs_json_at(vals, 2), "value")); CHECK(!strcmp(s, "2.5"), "float repr '%s'", s); free(s);
    s = pvs_json_to_pystr(pvs_json_get(pvs_json_at(vals, 3), "value")); CHECK(!strcmp(s, "True"), "bool str"); free(s);
    CHECK(pvs_json_to_pystr(pvs_json_get(pvs_json_at(vals, 4), "value")) == NULL, "null -> None");
    pvs_json_free(j);
    CHECK(pvs_json_parse("{\"a\":1,}", 8) == NULL, "trailing comma rejected");

    /* --- electricity prices (pvsapp_prices.inc) --- */
    {
        static price_list L;
        char err[256] = "";
        double v, carry = 0;
        int known;
#define NEAR(a, b) ((a) - (b) < 0.005 && (b) - (a) < 0.005)
        CHECK(price_setting("", &v, err, sizeof err) == PRICE_OFF && price_setting(" Average ", &v, err, sizeof err) == PRICE_AVERAGE
              && price_setting("list", &v, err, sizeof err) == PRICE_LIST, "price settings");
        CHECK(price_setting("$0,17", &v, err, sizeof err) == PRICE_ONE && NEAR(v * 100, 17), "one price");
        CHECK(price_setting("17", &v, err, sizeof err) == -1 && strstr(err, "0.17"), "cents refused: %s", err);
        CHECK(price_setting("nan", &v, err, sizeof err) == -1 && price_setting("-1", &v, err, sizeof err) == -1
              && price_setting("0.1.2", &v, err, sizeof err) == -1, "not a price");
        CHECK(price_us_average(2023) == 0.16 && price_us_average(2010) == price_us_average(2016)
              && price_us_average(2050) == price_us_average(2026), "U.S. average");

        /* use by tiers, charges on every kWh, a monthly charge and a credit per kWh produced */
        const char *city = "\xEF\xBB\xBF# city\r\n[2026-07-01]\r\nmonthly = $12.00\r\nup to 400 kWh = 0.05\r\nup to 1000 = 0.06\r\n"
            "Up  to 2000 = 0.08\r\nabove 2000 = 0.12 ; the rest\r\nper_kwh = 0.04\r\nper_kwh = 0.01\r\nper_kwh = 0.02\r\n"
            "solar = 0.13\r\n\r\n[2025-01]\r\nprice = 0.10\r\n";
        CHECK(!price_list_parse(city, &L, err, sizeof err) && L.n == 2 && !strcmp(L.set[0].from, "2025-01-01"), "price list: %s", err);
        const price_set *p = price_for(&L, "2026-10", &known);
        CHECK(p == &L.set[1] && known && p->n == 4 && p->detailed && p->solar_set, "prices from 2026-07");
        price_month r = price_calc(p, 400, 900, &carry);
        CHECK(r.has_bill && NEAR(r.charges, 125) && NEAR(r.credit, 52) && NEAR(r.bill, 73) && carry == 0, "bill %.4f", r.bill);
        r = price_calc(p, 1500, 900, &carry);
        CHECK(NEAR(r.bill, 0) && NEAR(r.credit, 125) && NEAR(carry, 70) && NEAR(r.earned, 195), "credit left over %.4f", carry);
        r = price_calc(p, 0, 900, &carry);
        CHECK(NEAR(r.bill, 55) && carry == 0 && r.earned == 0 && NEAR(r.rate * 100, 13), "credit used later %.4f", r.bill);
        CHECK(NEAR(price_energy(p, 2500), 400 * .05 + 600 * .06 + 1000 * .08 + 500 * .12 + 2500 * .07), "all tiers");
        CHECK(!price_calc(p, 100, -1, &carry).has_bill && !price_calc(p, 100, 100, NULL).has_bill, "no bill without home use");
        {   /* line by line: the same total, unreached tiers left out, names from the comments */
            price_line l[PRICE_TIERS + PRICE_EXTRAS];
            double sum = 0;
            int k = price_lines(p, 900, l);
            for (int i = 0; i < k; i++) sum += l[i].amount;
            double none = 0;
            CHECK(NEAR(sum, price_calc(p, 0, 900, &none).charges), "lines add up: %g", sum);
            CHECK(l[0].kind == 't' && l[0].to == 400 && l[1].from == 400 && NEAR(l[1].kwh, 500) && l[2].kind == 'k' && l[k - 1].kind == 'm', "lines in order");
            CHECK(price_lines(p, 0, l) == 1 + p->nextra && l[0].kwh == 0, "nothing used: one tier");
            CHECK(price_lines(p, 2500, l) == 4 + p->nextra && l[3].to == 0 && NEAR(l[3].kwh, 500), "last tier has no end");
        }
        CHECK(price_for(&L, "2026-06", &known) == &L.set[0] && known, "older prices");
        CHECK(price_for(&L, "2020-01", &known) == &L.set[0] && !known, "before the first date");
        r = price_calc(&L.set[0], 300, 500, &carry);
        CHECK(!r.has_bill && NEAR(r.earned, 30), "one price has no bill");

        /* solar worth what it replaces: the dearest kWh first */
        CHECK(!price_list_parse("up to 100 = 0.10\nabove 100 = 0.20\nmonthly = 5\nsolar = same\n", &L, err, sizeof err), "same: %s", err);
        carry = 0;
        r = price_calc(L.set, 150, 200, &carry);
        CHECK(NEAR(r.earned, 25) && NEAR(r.charges, 35) && NEAR(r.bill, 10), "same %.4f %.4f", r.earned, r.bill);
        r = price_calc(L.set, 250, 200, &carry);
        CHECK(NEAR(r.earned, 35) && NEAR(r.bill, 5) && NEAR(carry, 5), "same, more than used %.4f %.4f", r.bill, carry);

        {   /* names: from comments, cut at whole characters; too many lines are refused */
            static char many[2000];
            CHECK(!price_list_parse("price = 0.1\nper_kwh = 0.01 # power supply \r\nmonthly = 5\nper_kwh = 0.02 ; ## a # b\n"
                                    "monthly = 1 # 1234567890123456789012345678901234567890123456\xC3\xA9\n", &L, err, sizeof err), "names: %s", err);
            CHECK(L.set->nextra == 4 && !strcmp(L.set->extra[0].name, "power supply") && !L.set->extra[1].name[0] && !strcmp(L.set->extra[2].name, "a # b")
                  && strlen(L.set->extra[3].name) == 46 && NEAR(L.set->per_kwh * 100, 3) && L.set->monthly == 6, "names of charges");
            strcpy(many, "price = 0.1\n");
            for (int i = 0; i <= PRICE_EXTRAS; i++) strcat(many, "monthly = 1\n");
            CHECK(price_list_parse(many, &L, err, sizeof err) == -1 && strstr(err, "line 18"), "too many charges: %s", err);
        }
        static const char *bad[] = { "", "# only this\n", "monthly = 5\n", "price = 17\n", "price = 0.1\nprice = 0.2\n", "price\n", "cost = 1\n",
            "[2026-13]\nprice = 0.1\n", "[2026-02-30]\nprice = 0.1\n", "[soon]\nprice = 0.1\n", "[2026-01-01]\nprice = 0.1\n[2026-01]\nprice = 0.2\n",
            "up to 300 = 0.1\nup to 200 = 0.2\n", "up to 300 = 0.1\nabove 400 = 0.2\n", "above 300 = 0.2\n", "price = 0.1\nup to 300 = 0.1\n",
            "up to 300 = 0.1\nabove 300 = 0.2\nup to 500 = 0.3\n", "[2026-01]\n[2027-01]\nprice = 0.1\n", "price = x\n" };
        for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
            err[0] = 0;
            CHECK(price_list_parse(bad[i], &L, err, sizeof err) == -1 && err[0], "bad list %zu accepted", i);
        }
        CHECK(!price_list_parse("[2024-02-29]\nprice = 0.1", &L, err, sizeof err), "leap day: %s", err);
    }

    /* --- errors / probe exception set --- */
    CHECK(pvs_err_is_endpoint_probe(PVS_ERR_KEY) && pvs_err_is_endpoint_probe(PVS_ERR_AUTHENTICATION), "probe exceptions");
    CHECK(!pvs_err_is_endpoint_probe(PVS_ERR), "base PVSError not in ENDPOINT_PROBE_EXCEPTIONS");

    /* --- wrapping the previous error message keeps it intact --- */
    {
        pvs_t *q = pvs_new("127.0.0.1", NULL, NULL);
        char *ref2;
        pvs_generate_client_reference_id(q, &ref2);   /* sets an error message */
        char before[256];
        snprintf(before, sizeof before, "General error (%s)", pvs_last_error());
        /* the same wrapping pattern the library uses internally */
        extern pvs_err pvs_raise(pvs_err, const char *, ...);
        pvs_raise(PVS_ERR, "General error (%s)", pvs_last_error());
        CHECK(!strcmp(pvs_last_error(), before), "error wrapping not garbled: '%s'", pvs_last_error());
        pvs_free(q);
    }

    /* --- updater registry --- */
    size_t nu;
    pvs_get_updaters(&nu);
    CHECK(nu == 5, "5 default updaters");
    static const pvs_updater_class custom = { "Custom", NULL, NULL, NULL };
    pvs_register_updater(&custom);
    pvs_get_updaters(&nu);
    CHECK(nu == 6, "register_updater appends");
    pvs_unregister_updater(&custom);
    pvs_get_updaters(&nu);
    CHECK(nu == 5, "remover removes");

    /* --- client reference id (pypvs always raises AttributeError) --- */
    pvs_t *p = pvs_new("127.0.0.1", NULL, NULL);
    char *ref;
    CHECK(pvs_generate_client_reference_id(p, &ref) == PVS_ERR_AUTHENTICATION, "no serial -> auth error");
    CHECK(pvs_supported_features(p) == -1, "features before probe");
    pvs_free(p);

    printf("%s: %d/%d checks passed\n", fails ? "FAIL" : "PASS", checks - fails, checks);
    return fails != 0;
}
