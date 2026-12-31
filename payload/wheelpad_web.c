/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Live HTTP Web Tuning & Telemetry Dashboard for ps5-g29-ffb (port 26452). */
#include "wheelpad_web.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char WEB_HTML[] =
    "<!doctype html><html lang='es'><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1,maximum-scale=1'>"
    "<title>ps5-g29-ffb Cockpit</title><style>"
    ":root{--bg:#0d1117;--card:#161b22;--bd:#30363d;--tx:#e6edf3;--mut:#8b949e;--ac:#58a6ff;--ok:#3fb950;--wn:#d29922;--er:#f85149}"
    "*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--tx);font:14px/1.4 -apple-system,system-ui,sans-serif;padding:12px}"
    ".wrap{max-width:760px;margin:0 auto}.hdr{display:flex;justify-content:space-between;align-items:center;margin-bottom:10px}"
    ".hdr h1{font-size:18px;margin:0}.pill{padding:3px 9px;border-radius:99px;font-size:12px;font-weight:600;background:#1f2937;border:1px solid var(--bd)}"
    ".ok{color:var(--ok);border-color:var(--ok)}.wn{color:var(--wn);border-color:var(--wn)}.er{color:var(--er);border-color:var(--er)}"
    ".grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(155px,1fr));gap:8px;margin-bottom:10px}"
    ".card{background:var(--card);border:1px solid var(--bd);border-radius:10px;padding:12px;margin-bottom:10px}"
    ".k{font-size:11px;text-transform:uppercase;color:var(--mut);letter-spacing:.4px}.v{font-size:20px;font-weight:700;margin-top:2px}"
    ".sub{font-size:12px;color:var(--mut)}.bar{height:8px;background:#0b0f14;border-radius:4px;overflow:hidden;margin-top:5px}"
    ".bar i{display:block;height:100%;background:var(--ac);transition:width .15s}.bar.g i{background:var(--ok)}.bar.r i{background:var(--er)}.bar.w i{background:var(--wn)}"
    ".leds{display:flex;gap:6px;margin-top:6px}.led{width:14px;height:14px;border-radius:50%;background:#21262d;border:1px solid var(--bd)}"
    ".led.on0,.led.on1{background:#3fb950;box-shadow:0 0 8px #3fb950}.led.on2,.led.on3{background:#d29922;box-shadow:0 0 8px #d29922}.led.on4{background:#f85149;box-shadow:0 0 8px #f85149}"
    ".presets{display:grid;grid-template-columns:repeat(2,1fr);gap:8px;margin-bottom:10px}"
    "button{background:#21262d;color:var(--tx);border:1px solid var(--bd);border-radius:8px;padding:9px 10px;font:inherit;font-weight:600;cursor:pointer}"
    "button:active{transform:scale(.98)}button.pri{background:#1f6feb;border-color:#388bfd}"
    ".row{display:flex;align-items:center;justify-content:space-between;gap:10px;margin:10px 0}"
    ".row label{flex:1}.row input[type=range]{flex:1.4;accent-color:var(--ac)}.val{min-width:46px;text-align:right;font-weight:700}"
    ".togs{display:grid;grid-template-columns:repeat(auto-fit,minmax(210px,1fr));gap:8px;margin-top:8px}"
    ".tog{display:flex;align-items:center;justify-content:space-between;background:#0d1117;border:1px solid var(--bd);border-radius:8px;padding:8px 10px}"
    ".tog input{width:18px;height:18px;accent-color:var(--ok)}"
    "#msg{font-size:12px;color:var(--ok);min-height:18px;text-align:right}"
    "</style></head><body><div class='wrap'>"
    "<div class='hdr'><h1>G29 FFB <span id='ver' class='sub'></span></h1><div><span id='st' class='pill'>Conectando...</span> <span id='sf' class='pill ok'>24V 3A Safe</span></div></div>"
    "<div class='grid'>"
    "<div class='card'><div class='k'>Vehiculo</div><div class='v' id='veh'>--</div><div class='sub' id='vsub'>--</div></div>"
    "<div class='card'><div class='k'>Velocidad / Rango</div><div class='v'><span id='spd'>0</span> <span class='sub'>km/h</span></div><div class='sub'>Bloqueo <b id='rng'>--</b> | Lag <b id='lag'>--</b></div></div>"
    "<div class='card'><div class='k'>Fuerzas G / FFB</div><div class='v' id='gval'>0.0G</div><div class='sub'>Sp <b id='spv'>0%</b> Dp <b id='dpv'>0%</b> F <b id='cfv'>0%</b></div></div>"
    "<div class='card'><div class='k'>Carga Termica Motor</div><div class='v' id='thv'>0%</div><div class='bar w'><i id='thb' style='width:0%'></i></div><div class='leds' id='leds'><div class='led'></div><div class='led'></div><div class='led'></div><div class='led'></div><div class='led'></div></div></div>"
    "</div>"
    "<div class='card'><div class='k'>Pedales y Volante (<span id='ang'>0</span>&deg;) <span id='hb' class='pill' style='float:right;display:none'>FRENO MANO R1</span></div>"
    "<div class='sub' style='margin-top:6px'>Gas <span id='gp'>0%</span> (R2=<span id='r2'>0</span>)</div><div class='bar g'><i id='gb' style='width:0%'></i></div>"
    "<div class='sub' style='margin-top:6px'>Freno <span id='bp'>0%</span> (L2=<span id='l2'>0</span>)</div><div class='bar r'><i id='bb' style='width:0%'></i></div>"
    "<div class='sub' style='margin-top:6px'>Embrague <span id='cp'>0%</span></div><div class='bar'><i id='cb' style='width:0%'></i></div></div>"
    "<div class='card'><div class='k' style='margin-bottom:8px'>Perfiles Rapidos (Todos protegen tu G29 24V 3A)</div><div class='presets'>"
    "<button class='pri' onclick='preset(42,20,52,50,1,1)'>Seguro Diario</button>"
    "<button onclick='preset(48,24,62,65,1,1)'>Sim Realista</button>"
    "<button onclick='preset(34,14,58,45,1,1)'>Drift / Calle</button>"
    "<button onclick='preset(28,14,38,30,1,1)'>Ultra Suave</button>"
    "</div><div id='msg'></div>"
    "<div class='row'><label>Resorte / Caster</label><input id='c_spring' type='range' min='0' max='100' oninput='ui()'><span class='val' id='v_spring'>42%</span></div>"
    "<div class='row'><label>Amortiguacion</label><input id='c_damper' type='range' min='0' max='100' oninput='ui()'><span class='val' id='v_damper'>20%</span></div>"
    "<div class='row'><label>Fuerza FFB 6-DOF</label><input id='c_gain' type='range' min='0' max='100' oninput='ui()'><span class='val' id='v_gain'>52%</span></div>"
    "<div class='row'><label>Piso / Baches</label><input id='c_road' type='range' min='0' max='100' oninput='ui()'><span class='val' id='v_road'>50%</span></div>"
    "<div class='row'><label>Rango Manual (0=Auto)</label><input id='c_range' type='range' min='0' max='900' step='10' oninput='ui()'><span class='val' id='v_range'>Auto</span></div>"
    "<div class='togs'>"
    "<label class='tog'><span>Proteccion Motor 24V 3A</span><input id='c_safe_mode' type='checkbox' onchange='save()'></label>"
    "<label class='tog'><span>Embrague = Freno Mano R1</span><input id='c_clutch_handbrake' type='checkbox' onchange='save()'></label>"
    "<label class='tog'><span>Prioridad DualSense a Pie</span><input id='c_foot_yield' type='checkbox' onchange='save()'></label>"
    "<label class='tog'><span>Auto 24 Clases GTA VI</span><input id='c_auto_vehicle' type='checkbox' onchange='save()'></label>"
    "<label class='tog'><span>LEDs RPM</span><input id='c_leds' type='checkbox' onchange='save()'></label>"
    "<label class='tog'><span>Efectos Dinamicos</span><input id='c_effects' type='checkbox' onchange='save()'></label>"
    "<label class='tog'><span>Invertir FFB</span><input id='c_invert_ffb' type='checkbox' onchange='save()'></label>"
    "</div></div></div><script>"
    "let init=0,tm=0;const $=id=>document.getElementById(id);"
    "function ui(){['spring','damper','gain','road'].forEach(k=>$('v_'+k).textContent=$('c_'+k).value+'%');"
    "const r=+$('c_range').value;$('v_range').textContent=r?r+'\\u00b0':'Auto';clearTimeout(tm);tm=setTimeout(save,180);}"
    "function preset(sp,dp,gn,rd,sf,ch){$('c_spring').value=sp;$('c_damper').value=dp;$('c_gain').value=gn;$('c_road').value=rd;$('c_safe_mode').checked=!!sf;$('c_clutch_handbrake').checked=!!ch;ui();}"
    "function loadCfg(c){['spring','damper','gain','road','range'].forEach(k=>$('c_'+k).value=c[k]);"
    "['safe_mode','clutch_handbrake','foot_yield','auto_vehicle','leds','effects','invert_ffb'].forEach(k=>$('c_'+k).checked=!!c[k]);"
    "['spring','damper','gain','road'].forEach(k=>$('v_'+k).textContent=c[k]+'%');$('v_range').textContent=c.range?c.range+'\\u00b0':'Auto';}"
    "async function save(){const p=new URLSearchParams();"
    "['spring','damper','gain','road','range'].forEach(k=>p.set(k,$('c_'+k).value));"
    "['safe_mode','clutch_handbrake','foot_yield','auto_vehicle','leds','effects','invert_ffb'].forEach(k=>p.set(k,$('c_'+k).checked?1:0));"
    "try{const r=await fetch('/api/config',{method:'POST',body:p.toString()});if(r.ok){$('msg').textContent='Guardado y aplicado en PS5';setTimeout(()=>$('msg').textContent='',1800);}}catch(e){$('msg').textContent='Error de conexion';}}"
    "async function poll(){try{const d=await (await fetch('/api/status')).json();"
    "$('ver').textContent='v'+d.version;$('st').textContent=d.wheel?(d.ffb_native?'G29 FFB':'G29 PS4'):'Sin G29';"
    "$('st').className='pill '+(d.wheel?'ok':'er');$('sf').textContent=d.conf.safe_mode?'24V 3A Safe':'Safe OFF';$('sf').className='pill '+(d.conf.safe_mode?'ok':'wn');"
    "$('veh').textContent=d.veh_name;$('vsub').textContent=(d.title||'Menu')+' · '+d.preset+(d.foot_yielding?' · DualSense':'');"
    "$('spd').textContent=Math.round(d.speed_kmh);$('rng').textContent=d.range_deg+'\\u00b0';$('lag').textContent=d.lag_avg_ms.toFixed(1)+'ms';"
    "$('gval').textContent=(Math.abs(d.a_lat)/9.81).toFixed(2)+'G lat';$('spv').textContent=d.spring_pct+'%';$('dpv').textContent=d.damper_pct+'%';$('cfv').textContent=d.const_pct+'%';"
    "$('thv').textContent=d.thermal_pct+'%';$('thb').style.width=d.thermal_pct+'%';"
    "$('ang').textContent=d.steer_deg.toFixed(1);$('gp').textContent=d.gas_pct+'%';$('r2').textContent=d.r2;$('gb').style.width=d.gas_pct+'%';"
    "$('bp').textContent=d.brake_pct+'%';$('l2').textContent=d.l2;$('bb').style.width=d.brake_pct+'%';"
    "$('cp').textContent=d.clutch_pct+'%';$('cb').style.width=d.clutch_pct+'%';$('hb').style.display=d.handbrake_on?'inline-block':'none';"
    "const ls=$('leds').children;for(let i=0;i<5;i++)ls[i].className='led'+((d.led_mask&(1<<i))?' on'+i:'');"
    "if(!init){loadCfg(d.conf);init=1;}}catch(e){$('st').textContent='Desconectado';$('st').className='pill er';}}"
    "poll();setInterval(poll,250);</script></body></html>";

static int clamp_i(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static size_t send_response(char *out, size_t cap, const char *status, const char *ctype, const char *body,
                            size_t body_len)
{
    const int n = snprintf(out, cap,
                           "HTTP/1.1 %s\r\n"
                           "Content-Type: %s\r\n"
                           "Content-Length: %zu\r\n"
                           "Access-Control-Allow-Origin: *\r\n"
                           "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
                           "Cache-Control: no-store\r\n"
                           "Connection: close\r\n\r\n",
                           status, ctype, body_len);
    if (n < 0 || (size_t)n >= cap)
        return cap ? cap - 1 : 0;
    size_t hdr_len = (size_t)n;
    size_t copy = body_len;
    if (hdr_len + copy > cap)
        copy = cap - hdr_len;
    if (body && copy)
        memcpy(out + hdr_len, body, copy);
    if (hdr_len + copy < cap)
        out[hdr_len + copy] = 0;
    return hdr_len + copy;
}

static size_t format_status_json(const ffb_web_snap_t *s, char *buf, size_t cap)
{
    const ffb_conf_t *c = &s->conf;
    const int n = snprintf(
        buf, cap,
        "{\"version\":\"%s\",\"wheel\":%d,\"ffb_native\":%d,\"title\":\"%s\",\"preset\":\"%s\","
        "\"veh_name\":\"%s\",\"manual_mode\":%d,\"foot_yielding\":%d,\"tel_valid\":%d,\"in_vehicle\":%d,"
        "\"model_hash\":\"0x%08x\",\"speed_kmh\":%.1f,\"a_fwd\":%.2f,\"a_lat\":%.2f,\"a_up\":%.2f,"
        "\"steer_deg\":%.1f,\"gas_pct\":%d,\"brake_pct\":%d,\"clutch_pct\":%d,\"r2\":%d,\"l2\":%d,"
        "\"handbrake_on\":%d,\"range_deg\":%d,\"spring_pct\":%d,\"damper_pct\":%d,\"const_pct\":%d,"
        "\"thermal_pct\":%d,\"led_mask\":%u,\"reports_per_s\":%d,\"lag_avg_ms\":%.2f,\"lag_max_ms\":%.2f,"
        "\"tx_ok\":%u,\"conf\":{\"spring\":%d,\"damper\":%d,\"gain\":%d,\"road\":%d,\"safe_mode\":%d,"
        "\"effects\":%d,\"auto_vehicle\":%d,\"range\":%d,\"leds\":%d,\"invert_ffb\":%d,"
        "\"foot_yield\":%d,\"clutch_handbrake\":%d}}",
        s->version[0] ? s->version : "0.4.0", s->wheel_connected, s->ffb_native, s->title, s->preset,
        s->veh_name[0] ? s->veh_name : "Unknown", s->manual_mode, s->foot_yielding, s->tel_valid, s->in_vehicle,
        s->model_hash, s->speed_kmh, s->a_fwd, s->a_lat, s->a_up, s->steer_deg, s->gas_pct, s->brake_pct,
        s->clutch_pct, s->r2, s->l2, s->handbrake_on, s->range_deg, s->spring_pct, s->damper_pct, s->const_pct,
        s->thermal_pct, (unsigned)s->led_mask, s->reports_per_s, s->lag_avg_ms, s->lag_max_ms, s->tx_ok,
        c->spring, c->damper, c->gain, c->road, c->safe_mode, c->effects, c->auto_vehicle, c->range, c->leds,
        c->invert_ffb, c->foot_yield, c->clutch_handbrake);
    return (n > 0 && (size_t)n < cap) ? (size_t)n : (cap ? cap - 1 : 0);
}

static void apply_kv_to_conf(const char *k, int val, ffb_conf_t *c)
{
    if (!strcmp(k, "spring"))
        c->spring = clamp_i(val, 0, 100);
    else if (!strcmp(k, "damper"))
        c->damper = clamp_i(val, 0, 100);
    else if (!strcmp(k, "gain"))
        c->gain = clamp_i(val, 0, 100);
    else if (!strcmp(k, "road"))
        c->road = clamp_i(val, 0, 100);
    else if (!strcmp(k, "safe_mode"))
        c->safe_mode = val ? 1 : 0;
    else if (!strcmp(k, "effects"))
        c->effects = val ? 1 : 0;
    else if (!strcmp(k, "auto_vehicle"))
        c->auto_vehicle = val ? 1 : 0;
    else if (!strcmp(k, "range"))
        c->range = val <= 0 ? 0 : clamp_i(val, 40, 900);
    else if (!strcmp(k, "leds"))
        c->leds = val ? 1 : 0;
    else if (!strcmp(k, "invert_ffb"))
        c->invert_ffb = val ? 1 : 0;
    else if (!strcmp(k, "foot_yield"))
        c->foot_yield = val ? 1 : 0;
    else if (!strcmp(k, "clutch_handbrake"))
        c->clutch_handbrake = val ? 1 : 0;
}

static int parse_form_body(const char *body, size_t len, ffb_conf_t *c)
{
    int count = 0;
    size_t i = 0;
    while (i < len) {
        size_t start = i;
        while (i < len && body[i] != '&' && body[i] != '\n' && body[i] != '\r')
            i++;
        size_t seg = i - start;
        if (i < len)
            i++;
        if (seg == 0)
            continue;
        char pair[64];
        if (seg >= sizeof(pair))
            seg = sizeof(pair) - 1;
        memcpy(pair, body + start, seg);
        pair[seg] = 0;
        char *eq = strchr(pair, '=');
        if (!eq)
            continue;
        *eq = 0;
        char *k = pair;
        char *v = eq + 1;
        while (*k == ' ' || *k == '\t')
            k++;
        char *end = NULL;
        long lv = strtol(v, &end, 10);
        if (end && end != v) {
            apply_kv_to_conf(k, (int)lv, c);
            count++;
        }
    }
    return count;
}

size_t wheelpad_web_handle(const char *req, size_t req_len, const ffb_web_snap_t *snap,
                           web_apply_conf_fn apply_conf, void *ctx, char *out, size_t out_cap)
{
    if (!req || req_len < 10 || !snap || !out || out_cap < 128)
        return send_response(out, out_cap, "400 Bad Request", "text/plain", "bad request\n", 12);

    /* Parse request line: METHOD PATH HTTP/... */
    char method[8] = {0}, path[64] = {0};
    size_t p = 0;
    size_t m = 0;
    while (p < req_len && req[p] != ' ' && req[p] != '\r' && req[p] != '\n' && m + 1 < sizeof(method))
        method[m++] = req[p++];
    while (p < req_len && req[p] == ' ')
        p++;
    size_t pl = 0;
    while (p < req_len && req[p] != ' ' && req[p] != '?' && req[p] != '\r' && req[p] != '\n' && pl + 1 < sizeof(path))
        path[pl++] = req[p++];

    if (!strcmp(method, "OPTIONS"))
        return send_response(out, out_cap, "204 No Content", "text/plain", "", 0);

    if (!strcmp(method, "GET") && (!strcmp(path, "/") || !strcmp(path, "/index.html")))
        return send_response(out, out_cap, "200 OK", "text/html; charset=utf-8", WEB_HTML, sizeof(WEB_HTML) - 1);

    if (!strcmp(method, "GET") && !strcmp(path, "/api/status")) {
        char json[1536];
        const size_t n = format_status_json(snap, json, sizeof(json));
        return send_response(out, out_cap, "200 OK", "application/json", json, n);
    }

    if (!strcmp(method, "POST") && !strcmp(path, "/api/config")) {
        const char *hdr_end = NULL;
        for (size_t i = 0; i + 3 < req_len; i++) {
            if (req[i] == '\r' && req[i + 1] == '\n' && req[i + 2] == '\r' && req[i + 3] == '\n') {
                hdr_end = req + i + 4;
                break;
            }
        }
        if (!hdr_end)
            return send_response(out, out_cap, "400 Bad Request", "application/json", "{\"ok\":0,\"err\":\"no body\"}", 24);
        const size_t body_len = req_len - (size_t)(hdr_end - req);
        ffb_conf_t updated = snap->conf;
        if (parse_form_body(hdr_end, body_len, &updated) <= 0)
            return send_response(out, out_cap, "400 Bad Request", "application/json", "{\"ok\":0,\"err\":\"empty\"}", 22);
        if (apply_conf && apply_conf(ctx, &updated) != 0)
            return send_response(out, out_cap, "500 Internal Server Error", "application/json", "{\"ok\":0,\"err\":\"save\"}", 21);
        ffb_web_snap_t next = *snap;
        next.conf = updated;
        char json[1536];
        const size_t n = format_status_json(&next, json, sizeof(json));
        return send_response(out, out_cap, "200 OK", "application/json", json, n);
    }

    return send_response(out, out_cap, "404 Not Found", "text/plain", "not found\n", 10);
}
