/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* firewall.c - Windows Firewall check and one-click fix for pvsapp (see firewall.h).
 *
 * Uses Windows' own interfaces: INetFwPolicy2 (the firewall rules), INetworkListManager (the
 * network's Public / Private type) and GetBestInterfaceEx (which adapter leads to the
 * internet, i.e. the home network). Nothing is run besides pvsapp.exe itself. */
#define COBJMACROS
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>
#include <shellapi.h>
#include <initguid.h>       /* the CLSIDs / IIDs below are defined in this file */
#include <objbase.h>
#include <oleauto.h>
#include <netfw.h>
#include <netlistmgr.h>
#include <stdio.h>
#include <string.h>
#include "firewall.h"

#define FW_PROTO_ANY 256       /* NET_FW_IP_PROTOCOL_ANY, missing from MinGW's netfw.h */
#define RULE_NAME L"pvsapp (dashboard and Away from home)"
#define RULE_DESC L"Lets phones reach pvsapp: the dashboard on the home network and the phone app away from home. Added by pvsapp's \"Allow through Windows Firewall\" button."

/* ---------------------------------------------------------------- */
static void exe_path(WCHAR *p, DWORD n)
{
    if (!GetModuleFileNameW(NULL, p, n)) p[0] = 0;
}

static void to_utf8(const WCHAR *w, char *out, size_t n)
{
    if (!w || !WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)n, NULL, NULL)) out[0] = 0;
}

/* The adapter Windows would use to reach the internet = the home network's adapter. */
static int home_adapter(GUID *g)
{
    struct sockaddr_in dst = { 0 };
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = htonl(0x08080808);       /* a route lookup only: nothing is sent */
    DWORD idx = 0;
    if (GetBestInterfaceEx((struct sockaddr *)&dst, &idx) != NO_ERROR) return -1;
    ULONG len = 32768;
    IP_ADAPTER_ADDRESSES *aa = malloc(len);
    int found = -1;
    if (aa && GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_UNICAST | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST
                                   | GAA_FLAG_SKIP_DNS_SERVER, NULL, aa, &len) == NO_ERROR) {
        for (IP_ADAPTER_ADDRESSES *a = aa; a; a = a->Next) {
            if (a->IfIndex != idx) continue;
            WCHAR w[64];
            MultiByteToWideChar(CP_ACP, 0, a->AdapterName, -1, w, 64);
            if (SUCCEEDED(CLSIDFromString(w, g))) found = 0;
            break;
        }
    }
    free(aa);
    return found;
}

/* The home network in the Network List Manager (AddRef'd), or NULL. */
static INetwork *home_network(INetworkListManager *nlm)
{
    GUID want;
    if (home_adapter(&want)) return NULL;
    IEnumNetworkConnections *en = NULL;
    if (FAILED(INetworkListManager_GetNetworkConnections(nlm, &en)) || !en) return NULL;
    INetwork *out = NULL;
    INetworkConnection *c;
    ULONG got;
    while (!out && IEnumNetworkConnections_Next(en, 1, &c, &got) == S_OK && got) {
        GUID id;
        if (SUCCEEDED(INetworkConnection_GetAdapterId(c, &id)) && IsEqualGUID(&id, &want))
            INetworkConnection_GetNetwork(c, &out);
        INetworkConnection_Release(c);
    }
    IEnumNetworkConnections_Release(en);
    return out;
}

static int category_to_profile(NLM_NETWORK_CATEGORY c)
{
    return c == NLM_NETWORK_CATEGORY_PUBLIC ? NET_FW_PROFILE2_PUBLIC
         : c == NLM_NETWORK_CATEGORY_PRIVATE ? NET_FW_PROFILE2_PRIVATE : NET_FW_PROFILE2_DOMAIN;
}

/* Calls fn for every inbound firewall rule for the program `exe` (NULL = this pvsapp.exe). */
typedef void (*rule_fn)(INetFwRule *r, void *ctx);
static int for_rules_of(INetFwPolicy2 *pol, const WCHAR *exe, rule_fn fn, void *ctx)
{
    WCHAR me[MAX_PATH];
    if (exe) lstrcpynW(me, exe, MAX_PATH);
    else exe_path(me, MAX_PATH);
    INetFwRules *rules = NULL;
    if (FAILED(INetFwPolicy2_get_Rules(pol, &rules)) || !rules) return -1;
    IUnknown *u = NULL;
    IEnumVARIANT *ev = NULL;
    if (SUCCEEDED(INetFwRules_get__NewEnum(rules, &u)) && u) {
        IUnknown_QueryInterface(u, &IID_IEnumVARIANT, (void **)&ev);
        IUnknown_Release(u);
    }
    if (!ev) { INetFwRules_Release(rules); return -1; }
    VARIANT v;
    ULONG got;
    VariantInit(&v);
    while (IEnumVARIANT_Next(ev, 1, &v, &got) == S_OK && got) {
        INetFwRule *r = NULL;
        if (v.vt == VT_DISPATCH && v.pdispVal)
            IDispatch_QueryInterface(v.pdispVal, &IID_INetFwRule, (void **)&r);
        VariantClear(&v);
        if (!r) continue;
        BSTR app = NULL;
        NET_FW_RULE_DIRECTION dir = NET_FW_RULE_DIR_OUT;
        if (SUCCEEDED(INetFwRule_get_ApplicationName(r, &app)) && app && !_wcsicmp(app, me)
            && SUCCEEDED(INetFwRule_get_Direction(r, &dir)) && dir == NET_FW_RULE_DIR_IN)
            fn(r, ctx);
        SysFreeString(app);
        INetFwRule_Release(r);
    }
    IEnumVARIANT_Release(ev);
    INetFwRules_Release(rules);
    return 0;
}

static void tally(INetFwRule *r, void *ctx)
{
    fw_status *s = ctx;
    VARIANT_BOOL en = VARIANT_FALSE;
    long prof = 0, proto = 0;
    NET_FW_ACTION act = NET_FW_ACTION_BLOCK;
    INetFwRule_get_Enabled(r, &en);
    INetFwRule_get_Profiles(r, &prof);
    INetFwRule_get_Protocol(r, &proto);
    INetFwRule_get_Action(r, &act);
    if (en != VARIANT_TRUE || !(prof & s->profile)) return;
    if (act == NET_FW_ACTION_BLOCK) { s->blocked = 1; return; }
    if (proto == FW_PROTO_ANY || proto == NET_FW_IP_PROTOCOL_TCP) s->allow_tcp = 1;
    if (proto == FW_PROTO_ANY || proto == NET_FW_IP_PROTOCOL_UDP) s->allow_udp = 1;
}

int fw_check(fw_status *s) { return fw_check_exe(NULL, s); }

int fw_check_exe(const wchar_t *exe, fw_status *s)
{
    memset(s, 0, sizeof *s);
    HRESULT ci = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    INetworkListManager *nlm = NULL;
    INetFwPolicy2 *pol = NULL;
    if (SUCCEEDED(CoCreateInstance(&CLSID_NetworkListManager, NULL, CLSCTX_ALL, &IID_INetworkListManager, (void **)&nlm))) {
        INetwork *n = home_network(nlm);
        if (n) {
            NLM_NETWORK_CATEGORY cat;
            if (SUCCEEDED(INetwork_GetCategory(n, &cat))) s->profile = category_to_profile(cat);
            BSTR name = NULL;
            if (SUCCEEDED(INetwork_GetName(n, &name))) to_utf8(name, s->network, sizeof s->network);
            SysFreeString(name);
            INetwork_Release(n);
        }
        INetworkListManager_Release(nlm);
    }
    if (FAILED(CoCreateInstance(&CLSID_NetFwPolicy2, NULL, CLSCTX_INPROC_SERVER, &IID_INetFwPolicy2, (void **)&pol))) {
        snprintf(s->error, sizeof s->error, "Windows Firewall's settings could not be read.");
    } else {
        if (!s->profile) {                         /* home network not found: use what is active */
            long cur = 0;
            INetFwPolicy2_get_CurrentProfileTypes(pol, &cur);
            s->profile = cur & NET_FW_PROFILE2_PUBLIC ? NET_FW_PROFILE2_PUBLIC : cur & NET_FW_PROFILE2_PRIVATE ? NET_FW_PROFILE2_PRIVATE : NET_FW_PROFILE2_DOMAIN;
        }
        VARIANT_BOOL on = VARIANT_TRUE;
        INetFwPolicy2_get_FirewallEnabled(pol, (NET_FW_PROFILE_TYPE2)s->profile, &on);
        s->firewall_on = on == VARIANT_TRUE;
        if (for_rules_of(pol, exe, tally, s)) snprintf(s->error, sizeof s->error, "Windows Firewall's rules could not be read.");
        else s->checked = 1;
        INetFwPolicy2_Release(pol);
    }
    s->ok = s->checked && (!s->firewall_on || (s->allow_tcp && s->allow_udp && !s->blocked));
    if (SUCCEEDED(ci)) CoUninitialize();
    return s->checked ? 0 : -1;
}

/* ---------------------------------------------------------------- */
static void disable_blocks(INetFwRule *r, void *ctx)
{
    NET_FW_ACTION act = NET_FW_ACTION_ALLOW;
    VARIANT_BOOL en = VARIANT_FALSE;
    INetFwRule_get_Action(r, &act);
    INetFwRule_get_Enabled(r, &en);
    if (act == NET_FW_ACTION_BLOCK && en == VARIANT_TRUE) {
        INetFwRule_put_Enabled(r, VARIANT_FALSE);   /* switched off, not deleted: easy to undo */
        (*(int *)ctx)++;
    }
}

int fw_fix_elevated(void)
{
    HRESULT ci = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    int code = 0;
    /* 1. the home network: Public -> Private */
    INetworkListManager *nlm = NULL;
    if (SUCCEEDED(CoCreateInstance(&CLSID_NetworkListManager, NULL, CLSCTX_ALL, &IID_INetworkListManager, (void **)&nlm))) {
        INetwork *n = home_network(nlm);
        NLM_NETWORK_CATEGORY cat;
        if (n && SUCCEEDED(INetwork_GetCategory(n, &cat)) && cat == NLM_NETWORK_CATEGORY_PUBLIC
            && FAILED(INetwork_SetCategory(n, NLM_NETWORK_CATEGORY_PRIVATE)))
            code = 2;
        if (n) INetwork_Release(n);
        INetworkListManager_Release(nlm);
    }
    /* 2. rules: old block rules off, then our allow rule (replacing an earlier one) */
    INetFwPolicy2 *pol = NULL;
    if (FAILED(CoCreateInstance(&CLSID_NetFwPolicy2, NULL, CLSCTX_INPROC_SERVER, &IID_INetFwPolicy2, (void **)&pol))) {
        code = 4;
    } else {
        int off = 0;
        for_rules_of(pol, NULL, disable_blocks, &off);
        INetFwRules *rules = NULL;
        INetFwRule *r = NULL;
        WCHAR me[MAX_PATH];
        exe_path(me, MAX_PATH);
        if (FAILED(INetFwPolicy2_get_Rules(pol, &rules)) || !rules
            || FAILED(CoCreateInstance(&CLSID_NetFwRule, NULL, CLSCTX_INPROC_SERVER, &IID_INetFwRule, (void **)&r))) {
            if (!code) code = 3;
        } else {
            BSTR name = SysAllocString(RULE_NAME), desc = SysAllocString(RULE_DESC), app = SysAllocString(me);
            INetFwRules_Remove(rules, name);          /* our own earlier rule, if any (unique name) */
            INetFwRule_put_Name(r, name);
            INetFwRule_put_Description(r, desc);
            INetFwRule_put_ApplicationName(r, app);
            INetFwRule_put_Protocol(r, FW_PROTO_ANY);
            INetFwRule_put_Direction(r, NET_FW_RULE_DIR_IN);
            INetFwRule_put_Action(r, NET_FW_ACTION_ALLOW);
            INetFwRule_put_Profiles(r, NET_FW_PROFILE2_PRIVATE | NET_FW_PROFILE2_DOMAIN);
            INetFwRule_put_Enabled(r, VARIANT_TRUE);
            if (FAILED(INetFwRules_Add(rules, r)) && !code) code = 3;
            SysFreeString(name); SysFreeString(desc); SysFreeString(app);
        }
        if (r) INetFwRule_Release(r);
        if (rules) INetFwRules_Release(rules);
        INetFwPolicy2_Release(pol);
    }
    if (SUCCEEDED(ci)) CoUninitialize();
    return code;
}

const char *fw_fix_message(int code)
{
    switch (code) {
    case 0: return "Done: pvsapp is allowed through Windows Firewall on your home network.";
    case 2: return "pvsapp is allowed on home (Private) networks, but Windows would not change your network from "
                   "Public to Private. Change it in Windows Settings > Network & internet > your connection > "
                   "Network profile type: Private.";
    case 3: return "Windows Firewall did not accept the new rule.";
    case 4: return "Windows Firewall's settings could not be opened.";
    default: return "The fix did not finish.";
    }
}

int fw_request_fix(HWND owner, char *msg, size_t n)
{
    WCHAR me[MAX_PATH];
    exe_path(me, MAX_PATH);
    SHELLEXECUTEINFOW sei;
    memset(&sei, 0, sizeof sei);
    sei.cbSize = sizeof sei;
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    sei.hwnd = owner;
    sei.lpVerb = L"runas";
    sei.lpFile = me;
    sei.lpParameters = L"--allow-firewall";
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei)) {
        DWORD e = GetLastError();
        if (e == ERROR_CANCELLED) { snprintf(msg, n, "Nothing was changed: Windows' permission prompt was answered No."); return 1; }
        snprintf(msg, n, "Windows could not start the fix (error %lu).", (unsigned long)e);
        return -1;
    }
    DWORD code = 1;
    if (sei.hProcess) {
        WaitForSingleObject(sei.hProcess, 60000);
        GetExitCodeProcess(sei.hProcess, &code);
        CloseHandle(sei.hProcess);
    }
    snprintf(msg, n, "%s", code == STILL_ACTIVE ? "The fix is taking too long." : fw_fix_message((int)code));
    return code == 0 ? 0 : -1;
}

void fw_status_json(const fw_status *s, char *out, size_t n)
{
    char net[300] = "";
    size_t o = 0;
    for (const char *p = s->network; *p && o + 7 < sizeof net; p++) {   /* JSON-escape the name */
        unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') { net[o++] = '\\'; net[o++] = (char)c; }
        else if (c < 32) o += (size_t)snprintf(net + o, sizeof net - o, "\\u%04x", c);
        else net[o++] = (char)c;
    }
    net[o] = 0;
    snprintf(out, n, "{\"checked\":%s,\"ok\":%s,\"network\":\"%s\",\"network_type\":\"%s\",\"firewall_on\":%s,"
             "\"allow_tcp\":%s,\"allow_udp\":%s,\"blocked\":%s,\"error\":%s%s%s}",
             s->checked ? "true" : "false", s->ok ? "true" : "false", net,
             s->profile == NET_FW_PROFILE2_PUBLIC ? "public" : s->profile == NET_FW_PROFILE2_PRIVATE ? "private"
             : s->profile == NET_FW_PROFILE2_DOMAIN ? "domain" : "unknown",
             s->firewall_on ? "true" : "false", s->allow_tcp ? "true" : "false", s->allow_udp ? "true" : "false",
             s->blocked ? "true" : "false", s->error[0] ? "\"" : "null", s->error, s->error[0] ? "\"" : "");
}
