#include "web/status_page.hpp"

#include "cogitor/core/json.hpp"

namespace cogitor_example {

namespace {

bool put_field(cogitor::JsonWriter& w, std::string_view key, std::string_view value) noexcept
{
    return w.key(key) && w.string(value);
}

bool put_flag(cogitor::JsonWriter& w, std::string_view key, bool value) noexcept
{
    return w.key(key) && w.boolean(value);
}

bool put_count(cogitor::JsonWriter& w, std::string_view key, uint64_t value) noexcept
{
    return w.key(key) && w.u64(value);
}

} // namespace

cogitor::Result<std::size_t> render_status(const NodeStatus& st, std::span<char> out) noexcept
{
    using namespace cogitor;
    JsonWriter w(out);
    bool ok = w.begin_object();
    ok = ok && put_field(w, "fw", st.fw_version);
    ok = ok && put_field(w, "host", st.platform_host);
    ok = ok && put_field(w, "product", st.product_id);
    ok = ok && put_field(w, "device", st.device_id);
    ok = ok && put_flag(w, "online", st.iot_online);
    ok = ok && put_flag(w, "tls", st.iot_tls);
    ok = ok && put_flag(w, "ntp", st.ntp_synced);
    ok = ok && w.key("net") && w.begin_object();
    ok = ok && put_flag(w, "up", st.net_up);
    ok = ok && put_flag(w, "link", st.link_ready);
    ok = ok && put_flag(w, "wifi", st.wifi_associated);
    ok = ok && put_field(w, "ip", st.ip);
    ok = ok && put_field(w, "ssid", st.ssid);
    ok = ok && w.key("rssi") && w.i64(st.rssi);
    ok = ok && put_count(w, "channel", st.channel);
    ok = ok && put_count(w, "baud", st.link_baud);
    ok = ok && w.end_object();
    ok = ok && w.key("iot") && w.begin_object();
    ok = ok && put_count(w, "connects", st.iot_connects);
    ok = ok && put_count(w, "reconnects", st.iot_reconnects);
    ok = ok && put_count(w, "failures", st.iot_connect_failures);
    ok = ok && put_count(w, "metrics", st.metrics_sent);
    ok = ok && (st.iot_last_error.empty() || put_field(w, "last_error", st.iot_last_error));
    ok = ok && w.end_object();
    ok = ok && put_count(w, "uptime_s", st.uptime_s);
    ok = ok && put_count(w, "heap_free", st.heap_free);
    ok = ok && put_flag(w, "led", st.led_on);
    ok = ok && w.end_object();
    if (!ok) {
        return w.overflowed() ? Status::NoMem : Status::IoError;
    }
    const Result<std::size_t> r = w.finish();
    if (!r) {
        return Status::NoMem;
    }
    return r;
}

std::string_view index_html() noexcept
{
    static constexpr std::string_view kPage = R"HTML(<!doctype html>
<meta charset="utf-8">
<title>Cogitor STM32 node</title>
<style>
body{font:14px/1.5 ui-monospace,Menlo,Consolas,monospace;margin:2rem auto;max-width:44rem;
padding:0 1rem;color:#e6e6e6;background:#14171a}
h1{font-size:1.1rem;letter-spacing:.04em;text-transform:uppercase;color:#8fd3a0}
section{margin:1.2rem 0;padding:1rem;border:1px solid #2c3238;border-radius:.5rem}
h2{font-size:.8rem;margin:0 0 .6rem;color:#7f8b95;text-transform:uppercase}
dl{display:grid;grid-template-columns:9rem 1fr;gap:.25rem .75rem;margin:0}
dt{color:#7f8b95}dd{margin:0;word-break:break-all}
.on{color:#8fd3a0}.off{color:#e0777a}
button{font:inherit;padding:.4rem .9rem;border:1px solid #2c3238;border-radius:.4rem;
background:#1d2226;color:#e6e6e6;cursor:pointer}
#err{color:#e0777a;min-height:1.2em}
</style>
<h1>Cogitor STM32 node</h1>
<p id="err"></p>
<section><h2>Platform</h2><dl id="p"></dl></section>
<section><h2>Link</h2><dl id="l"></dl></section>
<section><h2>Node</h2><dl id="n"></dl></section>
<section><h2>Controls</h2><button id="led" type="button">toggle LED</button></section>
<script>
const flag=v=>`<span class="${v?'on':'off'}">${v?'yes':'no'}</span>`;
const row=(k,v)=>`<dt>${k}</dt><dd>${v}</dd>`;
function fill(id,pairs){document.getElementById(id).innerHTML=
pairs.filter(p=>p!==null).map(p=>row(p[0],p[1])).join('')}
async function tick(){
 let err='';
 try{
  const r=await fetch('/api/status',{cache:'no-store'});
  if(!r.ok)throw new Error('status '+r.status);
  const s=await r.json();
  fill('p',[['host',s.host],['product',s.product],['device',s.device],
   ['session',flag(s.online)],['last error',s.iot.last_error||'-'],
   ['transport',s.tls?'MQTTS (TLS 1.2)':'plain TCP'],
   ['time sync',flag(s.ntp)]]);
  fill('l',[['netlink',flag(s.net.link)],['rate',(s.net.baud/1000000).toFixed(1)+' Mbit/s'],
   ['Wi-Fi',flag(s.net.wifi)],['SSID',s.net.ssid||'-'],['RSSI',s.net.rssi+' dBm'],
   ['channel',s.net.channel||'-'],['address',s.net.ip||'waiting for DHCP'],
   ['interface',flag(s.net.up)]]);
  fill('n',[['firmware',s.fw],['uptime',s.uptime_s+' s'],['free heap',s.heap_free+' B'],
   ['connects',s.iot.connects],['reconnects',s.iot.reconnects],
   ['failed attempts',s.iot.failures],['metrics sent',s.iot.metrics],
   ['LED',flag(s.led)]]);
 }catch(e){err=String(e.message||e)}
 document.getElementById('err').textContent=err;
}
document.getElementById('led').addEventListener('click',async()=>{
 const r=await fetch('/api/led',{method:'POST'});
 if(r.ok)tick();else document.getElementById('err').textContent='LED: '+r.status;
});
tick();setInterval(tick,2000);
</script>
)HTML";
    return kPage;
}

} // namespace cogitor_example
