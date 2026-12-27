#!/usr/bin/env python3
"""Generate the NSPanelManager Grafana dashboards (Prometheus datasource).

Writes nspanel-fleet.json and nspanel-panel.json next to this script. Design rules:
- One unit per panel, never two y-axes.
- Series colours follow the series name (palette-classic-by-name), so a filter never repaints survivors.
- Status colours (green/orange/red thresholds) only where the value means good/bad.
- Headlines are stat tiles; latencies are p50/p95/p99 from histogram buckets.
"""
import json
import pathlib

OUT = pathlib.Path(__file__).parent
DS = {"type": "prometheus", "uid": "${datasource}"}
MGR = 'job="nspanelmanager",role="manager"'
RI = "$__rate_interval"
NETWORK = [{"type": "value", "options": {"0": {"text": "none", "color": "red"}, "1": {"text": "Wi-Fi"}, "2": {"text": "Ethernet"}}}]
CLOCK = [{"type": "value", "options": {"0": {"text": "not set", "color": "orange"}, "1": {"text": "SNTP"}, "2": {"text": "manager"}}}]


class Layout:
    def __init__(self):
        self.y = 0
        self.x = 0
        self.row_h = 0
        self.next_id = 1

    def id(self):
        self.next_id += 1
        return self.next_id

    def place(self, w, h):
        if self.x + w > 24:
            self.y += self.row_h
            self.x = 0
            self.row_h = 0
        pos = {"x": self.x, "y": self.y, "w": w, "h": h}
        self.x += w
        self.row_h = max(self.row_h, h)
        return pos

    def newline(self):
        self.y += self.row_h
        self.x = 0
        self.row_h = 0


def target(expr, legend="", ref="A", instant=False, fmt=None):
    t = {"datasource": DS, "expr": expr, "legendFormat": legend, "refId": ref, "range": not instant, "instant": instant}
    if fmt:
        t["format"] = fmt
    return t


def row(L, title, collapsed=False):
    L.newline()
    p = {"type": "row", "title": title, "collapsed": collapsed, "gridPos": {"x": 0, "y": L.y, "w": 24, "h": 1}, "id": L.id(), "panels": []}
    L.y += 1
    return p


def collapsed_row(L, title, build):
    """A closed row; build() returns its panels, which Grafana keeps inside the row and only queries once it is opened."""
    p = row(L, title, collapsed=True)
    after = L.y
    p["panels"] = build()
    L.y, L.x, L.row_h = after, 0, 0
    return p


def thresholds(steps):
    return {"mode": "absolute", "steps": [{"color": c, "value": v} for c, v in steps]}


def stat(L, title, expr, unit="none", w=4, h=4, steps=None, desc="", decimals=None, mappings=None, legend="", text="auto"):
    p = {
        "type": "stat", "title": title, "description": desc, "datasource": DS, "id": L.id(), "gridPos": L.place(w, h),
        "targets": [target(expr, legend, instant=True)],
        "options": {"reduceOptions": {"calcs": ["lastNotNull"], "fields": "", "values": False},
                    "colorMode": "value" if steps else "none", "graphMode": "none", "textMode": text, "justifyMode": "auto"},
        "fieldConfig": {"defaults": {"unit": unit, "thresholds": thresholds(steps or [("text", None)]),
                                     "color": {"mode": "thresholds"}, "mappings": mappings or []}, "overrides": []},
    }
    if decimals is not None:
        p["fieldConfig"]["defaults"]["decimals"] = decimals
    return p


def ts(L, title, targets, unit="none", w=12, h=8, desc="", stack=False, bars=False, min0=True, steps=None, legend_calcs=("mean", "max", "lastNotNull")):
    custom = {"lineWidth": 2, "fillOpacity": 0 if not (stack or bars) else 60, "showPoints": "never", "spanNulls": True,
              "axisSoftMin": 0 if min0 else None, "drawStyle": "bars" if bars else "line",
              "stacking": {"mode": "normal" if stack else "none", "group": "A"},
              "gradientMode": "none", "axisBorderShow": False, "thresholdsStyle": {"mode": "line" if steps else "off"}}
    return {
        "type": "timeseries", "title": title, "description": desc, "datasource": DS, "id": L.id(), "gridPos": L.place(w, h),
        "targets": targets,
        "options": {"legend": {"displayMode": "table", "placement": "right" if w >= 12 else "bottom", "calcs": list(legend_calcs), "showLegend": True},
                    "tooltip": {"mode": "multi", "sort": "desc"}},
        "fieldConfig": {"defaults": {"unit": unit, "custom": custom, "color": {"mode": "palette-classic-by-name"},
                                     "thresholds": thresholds(steps or [("green", None)])}, "overrides": []},
    }


def quantiles(metric, by, sel, legend_prefix, qs=(0.5, 0.95, 0.99)):
    out = []
    for i, q in enumerate(qs):
        label = f"p{int(q * 100)}"
        out.append(target(f'histogram_quantile({q}, sum by (le{", " + by if by else ""}) (rate({metric}_bucket{{{sel}}}[{RI}])))',
                          f"{legend_prefix}{label}", chr(65 + i)))
    return out


def by_quantile(metric, by, sel, q=0.95):
    return [target(f'histogram_quantile({q}, sum by (le, {by}) (rate({metric}_bucket{{{sel}}}[{RI}])))', "{{" + by + "}}")]


def table(L, title, targets, w=24, h=10, desc="", overrides=None, transformations=None):
    return {
        "type": "table", "title": title, "description": desc, "datasource": DS, "id": L.id(), "gridPos": L.place(w, h),
        "targets": targets,
        "options": {"showHeader": True, "cellHeight": "sm", "sortBy": [{"displayName": "Panel", "desc": False}]},
        "fieldConfig": {"defaults": {"custom": {"align": "auto", "cellOptions": {"type": "auto"}}}, "overrides": overrides or []},
        "transformations": transformations or [],
    }


def datasource_var():
    return {"name": "datasource", "label": "Prometheus", "type": "datasource", "query": "prometheus", "current": {}, "hide": 0, "refresh": 1}


def dashboard(uid, title, panels, variables, desc, links):
    return {
        "uid": uid, "title": title, "description": desc, "tags": ["nspanel", "nspanelmanager"], "timezone": "browser",
        "editable": True, "graphTooltip": 1, "refresh": "30s", "time": {"from": "now-6h", "to": "now"},
        "schemaVersion": 41, "templating": {"list": variables}, "panels": panels, "links": links,
        "annotations": {"list": [{
            "name": "Panel reboots", "datasource": DS, "enable": True, "iconColor": "rgba(150, 150, 150, 0.6)",
            "expr": 'changes(nspanel_uptime_seconds{panel=~"${panel:regex}"}[1m]) > 0 and nspanel_uptime_seconds{panel=~"${panel:regex}"} < 120',
            "titleFormat": "{{panel}} rebooted", "step": "60s", "hide": False}]} if uid == "nspanel-panel" else {"list": []},
    }


# --------------------------------------------------------------------------------------------- fleet
def fleet():
    L = Layout()
    P = []
    up_mapping = [{"type": "value", "options": {"0": {"text": "down", "color": "red"}, "1": {"text": "up", "color": "green"}}}]

    P.append(row(L, "Fleet"))
    P.append(stat(L, "Panels online", 'sum(nspm_panels{state="online"})', steps=[("text", None)], w=4,
                  desc="Accepted panels the manager sees as ONLINE."))
    P.append(stat(L, "Panels offline", 'sum(nspm_panels{state="offline"})', steps=[("green", None), ("orange", 1)], w=4))
    P.append(stat(L, "Updating", 'sum(nspm_panels{state=~"updating_.*"})', steps=[("text", None), ("blue", 1)], w=4))
    P.append(stat(L, "Behind staged firmware",
                  'count((max by (panel, model, md5_firmware) (nspm_panel_info) unless on(model, md5_firmware) label_replace(label_replace(nspm_staged_image_info{type="firmware"}, "md5_firmware", "$1", "md5", "(.*)"), "model", "$1", "variant", "(.*)")) and on(panel) (max by (panel) (nspm_panel_up) == 1)) or vector(0)',
                  steps=[("green", None), ("orange", 1)], w=4,
                  desc="Panels that are up and whose running firmware md5 differs from the image staged for their model."))
    P.append(stat(L, "Panels with updates pending", 'count(max by (panel) (nspm_panel_update_pending) == 1) or vector(0)', steps=[("green", None), ("orange", 1)], w=4,
                  desc="Panels with at least one image (firmware, LittleFS or TFT) the manager says is newer than what the panel runs."))
    P.append(stat(L, "Manager warnings", 'sum(nspm_warnings_active) or vector(0)', steps=[("green", None), ("orange", 1)], w=4))

    P.append({
        "type": "state-timeline", "title": "Panel up", "datasource": DS, "id": L.id(), "gridPos": L.place(24, 9),
        "description": "nspm_panel_up from the manager: 1 while online or updating, 0 while waiting, rebooting or offline.",
        "targets": [target("max by (panel) (nspm_panel_up)", "{{panel}}")],
        "options": {"showValue": "never", "rowHeight": 0.8, "mergeValues": True, "alignValue": "left", "legend": {"showLegend": False}},
        "fieldConfig": {"defaults": {"mappings": up_mapping, "color": {"mode": "thresholds"},
                                     "thresholds": thresholds([("red", None), ("green", 1)])}, "overrides": []},
    })

    P.append(table(L, "Panels", [
        target('max by (panel, model, interface, ip, md5_firmware, md5_littlefs, md5_tft) (nspm_panel_info)', "", "A", True, "table"),
        target("max by (panel) (nspm_panel_up)", "", "B", True, "table"),
        target("max by (panel) (nspm_panel_wifi_rssi_dbm)", "", "C", True, "table"),
        target("max by (panel) (nspm_panel_temperature_celsius)", "", "D", True, "table"),
        target("max by (panel) (nspm_panel_heap_used_ratio)", "", "E", True, "table"),
        target("max by (panel) (time() - nspm_panel_last_status_report_timestamp_seconds)", "", "F", True, "table"),
        target('count by (panel) (up{job="nspanelmanager",role="panel"} == 1)', "", "G", True, "table"),
    ], h=17, desc="One row per panel. 'Metrics' = the panel's own /metrics is being scraped (metrics firmware).",
        transformations=[
            {"id": "merge", "options": {}},
            {"id": "organize", "options": {
                "excludeByName": {"Time": True},
                "renameByName": {"panel": "Panel", "model": "Model", "interface": "Network", "ip": "IP", "md5_firmware": "Firmware", "md5_littlefs": "LittleFS", "md5_tft": "TFT",
                                 "Value #B": "Up", "Value #C": "RSSI", "Value #D": "Temp", "Value #E": "Heap used",
                                 "Value #F": "Report age", "Value #G": "Metrics", "Value #A": "info"},
                "indexByName": {"panel": 0, "Value #B": 1, "ip": 2, "Value #C": 3, "Value #D": 4, "Value #E": 5, "Value #F": 6,
                                "Value #G": 7, "model": 8, "interface": 9, "md5_firmware": 10, "md5_littlefs": 11, "md5_tft": 12}}},
            {"id": "organize", "options": {"excludeByName": {"info": True}}},
        ],
        overrides=[
            {"matcher": {"id": "byName", "options": "Up"}, "properties": [{"id": "mappings", "value": up_mapping},
                                                                          {"id": "custom.cellOptions", "value": {"type": "color-text"}}]},
            {"matcher": {"id": "byName", "options": "RSSI"}, "properties": [
                {"id": "unit", "value": "dBm"}, {"id": "custom.cellOptions", "value": {"type": "color-text"}},
                {"id": "thresholds", "value": thresholds([("red", None), ("orange", -80), ("green", -70)])}]},
            {"matcher": {"id": "byName", "options": "Temp"}, "properties": [{"id": "unit", "value": "celsius"}, {"id": "decimals", "value": 1}]},
            {"matcher": {"id": "byName", "options": "Heap used"}, "properties": [{"id": "unit", "value": "percentunit"}, {"id": "decimals", "value": 0}]},
            {"matcher": {"id": "byName", "options": "Report age"}, "properties": [
                {"id": "unit", "value": "s"}, {"id": "decimals", "value": 0}, {"id": "custom.cellOptions", "value": {"type": "color-text"}},
                {"id": "thresholds", "value": thresholds([("green", None), ("orange", 120), ("red", 300)])}]},
            {"matcher": {"id": "byName", "options": "Metrics"}, "properties": [
                {"id": "mappings", "value": [{"type": "value", "options": {"1": {"text": "yes"}}}, {"type": "special", "options": {"match": "null", "result": {"text": "–"}}}]}]},
            {"matcher": {"id": "byRegexp", "options": "^(Up|RSSI|Temp|Heap used|Report age|Metrics|Network)$"}, "properties": [{"id": "custom.width", "value": 95}]},
            {"matcher": {"id": "byRegexp", "options": "^(IP|Model)$"}, "properties": [{"id": "custom.width", "value": 125}]},
            {"matcher": {"id": "byRegexp", "options": "Firmware|LittleFS|TFT"}, "properties": [
                {"id": "custom.width", "value": 110},
                {"id": "mappings", "value": [{"type": "regex", "options": {"pattern": "^(.{8}).*$", "result": {"text": "$1"}}}]}]},
        ]))

    P.append(ts(L, "Wi-Fi signal (RSSI)", [target("max by (panel) (nspm_panel_wifi_rssi_dbm)", "{{panel}}")], unit="dBm", min0=False,
                desc="From each panel's status report (works on any firmware). Below −80 dBm is marginal.", legend_calcs=("min", "mean", "lastNotNull")))
    P.append(ts(L, "Temperature", [target("max by (panel) (nspm_panel_temperature_celsius)", "{{panel}}")], unit="celsius", min0=False,
                desc="Panel temperature sensor, converted to °C by the manager.", legend_calcs=("min", "max", "lastNotNull")))
    P.append(ts(L, "Heap used", [target("max by (panel) (nspm_panel_heap_used_ratio)", "{{panel}}")], unit="percentunit",
                legend_calcs=("max", "lastNotNull")))
    P.append(ts(L, "Lowest task stack headroom", [target('min by (panel) (nspanel_task_stack_unused_bytes{job="nspanelmanager",role="panel"})', "{{panel}}")],
                unit="bytes", legend_calcs=("min", "lastNotNull"), steps=[("red", None), ("orange", 512), ("green", 1024)],
                desc="The least unused stack of any task on each panel (metrics firmware only). Detail on the panel dashboard."))
    P.append(ts(L, "Status report age", [target(f"max by (panel) (max_over_time((time() - nspm_panel_last_status_report_timestamp_seconds)[5m:30s]))", "{{panel}}")],
                unit="s", desc="Worst seconds-since-last-status-report in each 5 min window. A panel that is 'up' but stops reporting shows here first.",
                steps=[("green", None), ("orange", 120)], legend_calcs=("max", "lastNotNull")))
    P.append(ts(L, "Panel warnings and errors (log lines/min)",
                [target('sum by (panel) (rate(nspm_panel_log_lines_total{level=~"warning|error"}[' + RI + '])) * 60', "{{panel}}")],
                unit="none", desc="Warning + error log lines each panel sends to the manager, per minute.", legend_calcs=("mean", "max")))
    P.append(ts(L, "Configs sent (per hour, by reason)",
                [target('sum by (reason) (increase(nspm_panel_configs_sent_total[1h]))', "{{reason}}")], bars=True, stack=True,
                desc="Why each config was sent: startup, register (the panel connected), reload (settings saved in the web UI), buzzer_mute.", legend_calcs=("sum",)))
    P.append(ts(L, "config.json writes (per hour)",
                [target('sum by (panel) (increase(nspanel_config_saves_total{job="nspanelmanager",role="panel",outcome="written"}[1h]))', "{{panel}}")],
                bars=True, legend_calcs=("sum",),
                desc="Writes of the panel's config.json to LittleFS (metrics firmware with the config-save hardening). Saves skipped as unchanged are not counted here."))
    P.append(ts(L, "config.json problems (per hour)",
                [target('sum by (panel, caller, outcome) (increase(nspanel_config_saves_total{job="nspanelmanager",role="panel",outcome=~"refused_unreadable|lock_timeout|failed"}[1h]))',
                        "{{panel}} {{caller}} {{outcome}}"),
                 target('max by (panel) (nspanel_config_load_state{job="nspanelmanager",role="panel"} > 0)', "{{panel}} boot load state", "B")],
                bars=True, legend_calcs=("sum", "max"), steps=[("green", None), ("red", 1)],
                desc="Should stay empty. refused_unreadable: config.json could not be read at boot and is protected until saved from the web UI. "
                     "Boot load state: 1 = no config.json, 2 = unreadable."))

    FP = 'job="nspanelmanager",role="panel"'
    P.append(row(L, "Panel health (from the panels' own metrics)"))
    P.append(stat(L, "Failed allocations (24h)", f"sum(increase(nspanel_heap_alloc_failures_total{{{FP}}}[24h]))", w=4, decimals=0,
                  steps=[("green", None), ("orange", 1)], desc="Heap allocations that failed, on every panel and in every pool."))
    P.append(stat(L, "Booted after failed allocation", f"sum(nspanel_boot_after_alloc_failure{{{FP}}})", w=4, steps=[("green", None), ("red", 1)],
                  desc="Panels whose previous run ended after a failed heap allocation."))
    P.append(stat(L, "MQTT disconnects (24h)", f"sum(increase(nspanel_mqtt_disconnects_by_reason_total{{{FP}}}[24h]))", w=4, decimals=0,
                  desc="Includes every failed attempt to connect, so one long outage counts many times."))
    P.append(stat(L, "MQTT messages lost (24h)",
                  f"sum(increase(nspanel_mqtt_messages_dropped_total{{{FP}}}[24h])) + sum(increase(nspanel_mqtt_publish_async_dropped_total{{{FP}}}[24h]))",
                  w=4, decimals=0, steps=[("green", None), ("orange", 1)], desc="Received messages panels could not deliver, plus queued publishes they never sent."))
    P.append(stat(L, "Button events lost (24h)", f"sum(increase(nspanel_button_events_dropped_total{{{FP}}}[24h]))", w=4, decimals=0,
                  steps=[("green", None), ("orange", 1)], desc="Presses or releases the button queue had no room for."))
    P.append(stat(L, "Panels without a clock", f"count(nspanel_clock_source{{{FP}}} == 0) or vector(0)", w=4, steps=[("green", None), ("orange", 1)],
                  desc="Panels whose wall clock has not been set since boot, by SNTP or by the manager."))
    P.append(ts(L, "Failed allocations by panel (per hour)",
                [target(f"sum by (panel, pool) (increase(nspanel_heap_alloc_failures_total{{{FP}}}[1h])) > 0", "{{panel}} {{pool}}")], bars=True,
                legend_calcs=("max", "lastNotNull"), desc="Rolling one-hour count, by the pool the request was for. Only panels with failures are drawn."))
    P.append(ts(L, "MQTT disconnects by panel (per hour)",
                [target(f"sum by (panel) (increase(nspanel_mqtt_disconnects_by_reason_total{{{FP}}}[1h])) > 0", "{{panel}}")], bars=True,
                legend_calcs=("max", "lastNotNull"), desc="Rolling one-hour count, failed connection attempts included. The panel dashboard has the reasons."))
    P.append(ts(L, "Access point changes and Ethernet link losses (per hour)", [
        target(f"sum by (panel, reason) (increase(nspanel_wifi_ap_changes_total{{{FP}}}[1h])) > 0", "{{panel}} {{reason}}"),
        target(f"sum by (panel) (increase(nspanel_eth_link_downs_total{{{FP}}}[1h])) > 0", "{{panel}} Ethernet link lost", "B")], bars=True,
        legend_calcs=("max", "lastNotNull"),
        desc="Rolling one-hour count. Stalled: the panel left an access point the gateway did not answer through. Roamed: another one was much stronger."))
    P.append(table(L, "Last reset, network and clock", [
        target(f"max by (panel, reason) (nspanel_reset_reason{{{FP}}})", "", "A", True, "table"),
        target(f"max by (panel) (nspanel_uptime_seconds{{{FP}}})", "", "B", True, "table"),
        target(f"max by (panel) (nspanel_network_interface{{{FP}}})", "", "C", True, "table"),
        target(f"max by (panel) (nspanel_clock_source{{{FP}}})", "", "D", True, "table"),
    ], w=12, h=8, desc="Why each panel last reset, what carries its traffic, and what last set its clock.",
        transformations=[
            {"id": "merge", "options": {}},
            {"id": "organize", "options": {
                "excludeByName": {"Time": True, "Value #A": True},
                "renameByName": {"panel": "Panel", "reason": "Last reset", "Value #B": "Uptime", "Value #C": "Network", "Value #D": "Clock"},
                "indexByName": {"panel": 0, "reason": 1, "Value #B": 2, "Value #C": 3, "Value #D": 4}}},
        ],
        overrides=[
            {"matcher": {"id": "byName", "options": "Uptime"}, "properties": [{"id": "unit", "value": "s"}]},
            {"matcher": {"id": "byName", "options": "Network"}, "properties": [{"id": "mappings", "value": NETWORK}]},
            {"matcher": {"id": "byName", "options": "Clock"}, "properties": [{"id": "mappings", "value": CLOCK}]},
        ]))

    P.append(collapsed_row(L, "Humidity and pressure (panels with those sensors)", lambda: [
        ts(L, "Humidity", [target("max by (panel) (nspm_panel_humidity)", "{{panel}}")], unit="humidity", min0=False, legend_calcs=("min", "max", "lastNotNull"),
           desc="From the status report. Empty until a panel reports humidity."),
        ts(L, "Air pressure", [target("max by (panel) (nspm_panel_pressure)", "{{panel}}")], unit="pressurepa", min0=False,
           legend_calcs=("min", "max", "lastNotNull"), desc="From the status report. Empty until a panel reports pressure."),
    ]))

    P.append(row(L, "Manager: MQTT"))
    P.append(stat(L, "Broker connected", f"max(nspm_mqtt_connected{{{MGR}}})", w=4,
                  mappings=[{"type": "value", "options": {"0": {"text": "disconnected", "color": "red"}, "1": {"text": "connected", "color": "green"}}}],
                  steps=[("red", None), ("green", 1)]))
    P.append(stat(L, "Reconnects (24h)", f"sum(increase(nspm_mqtt_connects_total{{{MGR}}}[24h]))", w=4, steps=[("green", None), ("orange", 3)], decimals=0))
    P.append(stat(L, "Dropped messages (24h)", f"sum(increase(nspm_mqtt_messages_dropped_total{{{MGR}}}[24h])) or vector(0)", w=4,
                  steps=[("green", None), ("red", 1)], decimals=0, desc="Messages lost because the processing queue was full."))
    P.append(stat(L, "Queue depth (max)", f"max(nspm_mqtt_queue_depth_max{{{MGR}}})", w=4, steps=[("green", None), ("orange", 128), ("red", 230)],
                  desc="Highest processing-queue depth since the manager started (capacity 256)."))
    P.append(stat(L, "Buffered while disconnected", f"max(nspm_mqtt_buffered_messages{{{MGR}}})", w=4, steps=[("green", None), ("orange", 1)]))
    P.append(stat(L, "Retained topics", f"max(nspm_mqtt_retained_topics{{{MGR}}})", w=4))
    P.append(ts(L, "Messages received/s by topic class",
                [target(f"sum by (topic_class) (rate(nspm_mqtt_messages_received_total{{{MGR}}}[{RI}]))", "{{topic_class}}")], unit="reqps", stack=True))
    P.append(ts(L, "Messages published/s",
                [target(f"sum by (retained) (rate(nspm_mqtt_messages_published_total{{{MGR}}}[{RI}]))", "retained={{retained}}")], unit="reqps", stack=True))
    P.append(ts(L, "Queue wait p95 by topic class", by_quantile("nspm_mqtt_queue_wait_seconds", "topic_class", MGR), unit="s",
                desc="Time a received message waits before it's processed. Builds whose processing thread polls the queue every 100 ms show "
                     "waits spread evenly over 0–100 ms; with the thread woken on push (fix/mqtt-queue-wakeup) they should be well under 1 ms."))
    P.append(ts(L, "Handler time p95 by topic class", by_quantile("nspm_mqtt_handler_duration_seconds", "topic_class", MGR), unit="s"))
    P.append(ts(L, "Queue depth", [target(f"max(nspm_mqtt_queue_depth{{{MGR}}})", "depth"), target(f"max(nspm_mqtt_queue_depth_max{{{MGR}}})", "max since start", "B")],
                unit="none", legend_calcs=("max", "lastNotNull")))
    P.append(ts(L, "Queue full: subscribe-path waits & drops (per minute)", [
        target(f"sum(rate(nspm_mqtt_queue_full_waits_total{{{MGR}}}[{RI}])) * 60", "subscribe waits"),
        target(f"sum by (topic_class) (rate(nspm_mqtt_messages_dropped_total{{{MGR}}}[{RI}])) * 60", "dropped {{topic_class}}", "B"),
        target(f"sum(rate(nspm_mqtt_handler_exceptions_total{{{MGR}}}[{RI}])) * 60", "handler exceptions", "C"),
    ], unit="none", legend_calcs=("max", "sum")))
    P.append(ts(L, "Bytes received/s by topic class",
                [target(f"sum by (topic_class) (rate(nspm_mqtt_received_bytes_total{{{MGR}}}[{RI}]))", "{{topic_class}}")], unit="Bps", stack=True, w=6))
    P.append(ts(L, "Bytes published/s",
                [target(f"sum(rate(nspm_mqtt_published_bytes_total{{{MGR}}}[{RI}]))", "published")], unit="Bps", w=6))
    P.append(ts(L, "Broker disconnects & publish errors (per hour)", [
        target(f"sum(increase(nspm_mqtt_disconnects_total{{{MGR}}}[1h]))", "disconnects"),
        target(f"sum(increase(nspm_mqtt_publish_errors_total{{{MGR}}}[1h]))", "publish errors", "B"),
    ], bars=True, w=6, legend_calcs=("sum",)))
    P.append(ts(L, "Time blocked on a full queue (s/min)",
                [target(f"sum(rate(nspm_mqtt_queue_full_wait_seconds_total{{{MGR}}}[{RI}])) * 60", "blocked")], unit="s", w=6,
                desc="Seconds per minute the subscribe path spent waiting for room in the processing queue.", legend_calcs=("max", "mean")))

    conn_mapping = [{"type": "value", "options": {"0": {"text": "disconnected", "color": "red"}, "1": {"text": "connected, not authenticated", "color": "orange"},
                                                  "2": {"text": "authenticated", "color": "green"}}}]
    P.append(row(L, "Manager: integrations"))
    P.append(stat(L, "Home Assistant", f"max(nspm_home_assistant_connected{{{MGR}}}) + max(nspm_home_assistant_authenticated{{{MGR}}})", w=6,
                  mappings=conn_mapping, steps=[("red", None), ("orange", 1), ("green", 2)],
                  desc="WebSocket connection (nspm_home_assistant_connected) plus authentication (nspm_home_assistant_authenticated)."))
    P.append(stat(L, "OpenHAB", f"max(nspm_openhab_connected{{{MGR}}}) + max(nspm_openhab_authenticated{{{MGR}}})", w=6,
                  mappings=[{"type": "value", "options": {"0": {"text": "not connected"}, "1": {"text": "connected, not authenticated", "color": "orange"},
                                                          "2": {"text": "authenticated", "color": "green"}}}],
                  desc="Only meaningful if OpenHAB is configured."))
    P.append(stat(L, "Web UI clients", f"max(nspm_websocket_clients{{{MGR}}})", w=6))
    P.append(stat(L, "HA reconnects (24h)", f"sum(increase(nspm_home_assistant_reconnects_total{{{MGR}}}[24h]))", w=6, decimals=0,
                  steps=[("green", None), ("orange", 2)]))
    P.append(ts(L, "Home Assistant call latency p95 by domain", by_quantile("nspm_home_assistant_call_duration_seconds", "domain", MGR), unit="s",
                desc="call_service sent → result received."))
    P.append(ts(L, "Home Assistant call failures/min by domain",
                [target(f"sum by (domain) (rate(nspm_home_assistant_call_failures_total{{{MGR}}}[{RI}])) * 60", "{{domain}}")], legend_calcs=("max", "sum")))
    P.append(ts(L, "Home Assistant state changes/s by domain",
                [target(f"sum by (domain) (rate(nspm_home_assistant_state_changes_total{{{MGR}}}[{RI}]))", "{{domain}}")], unit="reqps", stack=True))
    P.append(ts(L, "Panel command → integration call, p95", by_quantile("nspm_panel_command_duration_seconds", "type", MGR), unit="s",
                desc="From a panel command arriving to the first HA/OpenHAB call it makes."))
    P.append(ts(L, "Integration messages/s", [
        target(f"sum(rate(nspm_home_assistant_messages_received_total{{{MGR}}}[{RI}]))", "HA received"),
        target(f"sum(rate(nspm_home_assistant_messages_sent_total{{{MGR}}}[{RI}]))", "HA sent", "B"),
        target(f"sum(rate(nspm_openhab_messages_received_total{{{MGR}}}[{RI}]))", "OpenHAB received", "C"),
        target(f"sum(rate(nspm_openhab_messages_sent_total{{{MGR}}}[{RI}]))", "OpenHAB sent", "D"),
    ], unit="reqps", desc="HA received is dominated by state_changed events for every entity in HA, not only the ones panels use."))
    P.append(ts(L, "Integration reconnects & auth failures (per hour)", [
        target(f"sum(increase(nspm_home_assistant_reconnects_total{{{MGR}}}[1h]))", "HA reconnects"),
        target(f"sum(increase(nspm_home_assistant_auth_failures_total{{{MGR}}}[1h]))", "HA auth failures", "B"),
        target(f"sum(increase(nspm_openhab_reconnects_total{{{MGR}}}[1h]))", "OpenHAB reconnects", "C"),
        target(f"sum(increase(nspm_openhab_auth_failures_total{{{MGR}}}[1h]))", "OpenHAB auth failures", "D"),
    ], bars=True, legend_calcs=("sum",)))

    P.append(row(L, "Manager: config, updates, services"))
    P.append(ts(L, "Config build time", quantiles("nspm_panel_config_build_seconds", "", MGR, ""), unit="s"))
    P.append(ts(L, "Panel updates by outcome (per hour)",
                [target(f"sum by (type, outcome) (increase(nspm_panel_updates_total{{{MGR}}}[1h]))", "{{type}} {{outcome}}")], bars=True,
                legend_calcs=("sum",)))
    P.append(ts(L, "Update duration p95 by type", by_quantile("nspm_panel_update_duration_seconds", "type", MGR), unit="s"))
    P.append(ts(L, "Album art requests/s (cache)",
                [target(f"sum by (cache) (rate(nspm_image_requests_total{{{MGR}}}[{RI}]))", "{{cache}}")], unit="reqps", stack=True))
    P.append(ts(L, "Weather fetches (per hour)", [target(f"sum by (outcome) (increase(nspm_weather_fetches_total{{{MGR}}}[1h]))", "{{outcome}}")],
                bars=True, legend_calcs=("sum",)))
    P.append(ts(L, "HTTP requests/s by route", [target(f"sum by (route, code) (rate(nspm_http_requests_total{{{MGR}}}[{RI}]))", "{{route}} {{code}}")],
                unit="reqps"))
    P.append(ts(L, "Status reports/min by panel",
                [target(f"sum by (panel) (rate(nspm_panel_status_reports_total{{{MGR}}}[{RI}])) * 60", "{{panel}}")],
                desc="About 2/min normally (every 30 s); faster during updates (every 1–5 s).", legend_calcs=("min", "mean", "lastNotNull")))
    P.append(ts(L, "Update progress", [target(f"max by (panel) (nspm_panel_update_progress_ratio{{{MGR}}}) > 0", "{{panel}}")],
                unit="percentunit", legend_calcs=("lastNotNull",), desc="Only panels with an update in progress are drawn."))
    P.append(ts(L, "Register requests (per hour)",
                [target(f"sum by (panel) (increase(nspm_panel_register_requests_total{{{MGR}}}[1h]))", "{{panel}}")], bars=True, stack=True,
                desc="A panel sends register_request on every MQTT connect, so this counts reconnects, not only reboots.", legend_calcs=("sum",)))
    P.append(ts(L, "Config bytes sent (per hour)",
                [target(f"sum by (panel) (increase(nspm_panel_config_bytes_total{{{MGR}}}[1h]))", "{{panel}}")], unit="bytes", bars=True, stack=True,
                legend_calcs=("sum",)))
    P.append(ts(L, "Weather data age", [target(f"time() - max(nspm_weather_last_success_timestamp_seconds{{{MGR}}})", "age")], unit="s",
                steps=[("green", None), ("orange", 3600)], desc="Seconds since the last successful weather fetch.", legend_calcs=("max", "lastNotNull")))
    P.append(ts(L, "Clock broadcasts (per hour)", [target(f"sum(increase(nspm_clock_broadcasts_total{{{MGR}}}[1h]))", "broadcasts")], bars=True,
                desc="Wall-clock time the manager publishes to panels (about once a minute).", legend_calcs=("sum",)))
    P.append(ts(L, "Album art convert time", quantiles("nspm_image_convert_duration_seconds", "", MGR, ""), unit="s"))
    P.append(ts(L, "Album art download time p95 by source", by_quantile("nspm_album_art_download_duration_seconds", "source", MGR), unit="s",
                desc="Downloading album art from Home Assistant's media player proxy or the integration's own URL. Requests time out at 5 s."))
    P.append(ts(L, "Web UI WebSocket messages/s",
                [target(f"sum by (direction) (rate(nspm_websocket_messages_total{{{MGR}}}[{RI}]))", "{{direction}}")], unit="reqps"))

    P.append(row(L, "Manager: process"))
    P.append(ts(L, "CPU", [target(f"rate(process_cpu_seconds_total{{{MGR}}}[{RI}])", "cpu")], unit="percentunit", w=8))
    P.append(ts(L, "Resident memory", [target(f"process_resident_memory_bytes{{{MGR}}}", "rss")], unit="bytes", w=8))
    P.append(ts(L, "Threads and open files", [target(f"process_threads{{{MGR}}}", "threads"), target(f"process_open_fds{{{MGR}}}", "open fds", "B")], w=8))

    return dashboard("nspanel-fleet", "NSPanel: Fleet & Manager", P, [datasource_var()],
                     "Fleet health from NSPanelManager's /prometheus/metrics, plus the manager's own MQTT, integrations and process metrics.",
                     [{"title": "Panel detail", "type": "link", "url": "/d/nspanel-panel", "keepTime": True, "includeVars": False, "icon": "dashboard"}])


# --------------------------------------------------------------------------------------------- panel detail
def panel_detail():
    L = Layout()
    P = []
    S = 'panel=~"${panel:regex}"'
    SP = 'job="nspanelmanager",role="panel",' + S
    var = {"name": "panel", "label": "Panel", "type": "query", "datasource": DS, "refresh": 2, "sort": 1, "multi": True, "includeAll": False,
           "query": {"query": 'label_values(nspanel_uptime_seconds, panel)', "refId": "panels"},
           "definition": "label_values(nspanel_uptime_seconds, panel)", "current": {}}

    P.append(row(L, "Overview"))
    P.append(stat(L, "Uptime", f"max by (panel) (nspanel_uptime_seconds{{{SP}}})", unit="s", w=4, legend="{{panel}}"))
    P.append(stat(L, "RSSI", f"max by (panel) (nspm_panel_wifi_rssi_dbm{{{S}}})", unit="dBm", w=4, legend="{{panel}}",
                  steps=[("red", None), ("orange", -80), ("green", -70)]))
    P.append(stat(L, "Temperature", f"max by (panel) (nspm_panel_temperature_celsius{{{S}}})", unit="celsius", w=4, decimals=1, legend="{{panel}}"))
    P.append(stat(L, "Internal heap free (min since boot)", f"min by (panel) (nspanel_heap_min_free_bytes{{{SP},pool=\"internal\"}})", unit="bytes", w=4, legend="{{panel}}",
                  desc="Internal RAM only (PSRAM excluded): every allocation under 16 KB comes from it."))
    P.append(stat(L, "Wi-Fi power save", f"max by (panel) (nspanel_wifi_power_save_mode{{{SP}}})", w=4, legend="{{panel}}",
                  mappings=[{"type": "value", "options": {"0": {"text": "awake (none)"}, "1": {"text": "modem sleep"}}}]))
    P.append(stat(L, "Log lines dropped (24h)", f"sum by (panel) (increase(nspanel_log_lines_dropped_total{{{SP}}}[24h]))", w=4, decimals=0,
                  legend="{{panel}}", steps=[("green", None), ("orange", 1)]))

    P.append(stat(L, "Last reset", f"max by (panel, reason) (nspanel_reset_reason{{{SP}}})", w=4, legend="{{panel}}: {{reason}}", text="name",
                  desc="esp_reset_reason() at boot: poweron, sw (a requested restart, updates included), panic, a watchdog, brownout, ..."))
    P.append(stat(L, "Network", f"max by (panel) (nspanel_network_interface{{{SP}}})", w=4, legend="{{panel}}", mappings=NETWORK,
                  desc="The interface carrying the panel's traffic."))
    P.append(stat(L, "Clock set by", f"max by (panel) (nspanel_clock_source{{{SP}}})", w=4, legend="{{panel}}", mappings=CLOCK,
                  desc="What last set the wall clock. The manager only does so while SNTP has not synced recently."))
    P.append(stat(L, "Failed allocations (24h)", f"sum by (panel) (increase(nspanel_heap_alloc_failures_total{{{SP}}}[24h]))", w=4, decimals=0,
                  legend="{{panel}}", steps=[("green", None), ("orange", 1)]))
    P.append(stat(L, "Booted after failed allocation", f"max by (panel) (nspanel_boot_after_alloc_failure{{{SP}}})", w=4, legend="{{panel}}",
                  steps=[("green", None), ("red", 1)], mappings=[{"type": "value", "options": {"0": {"text": "no"}, "1": {"text": "yes"}}}],
                  desc="Whether the previous run ended after a failed heap allocation."))
    P.append(stat(L, "Button events lost (24h)", f"sum by (panel) (increase(nspanel_button_events_dropped_total{{{SP}}}[24h]))", w=4, decimals=0,
                  legend="{{panel}}", steps=[("green", None), ("orange", 1)], desc="Presses or releases the button queue had no room for."))

    P.append(row(L, "MQTT task"))
    P.append(ts(L, "Handler time p95 by handler", by_quantile("nspanel_mqtt_handler_duration_seconds", "handler", SP), unit="s",
                desc="All handlers run one after another on the esp-mqtt task; a slow one delays everything behind it."))
    P.append(ts(L, "Share of MQTT task time by handler",
                [target(f"sum by (handler) (rate(nspanel_mqtt_handler_duration_seconds_sum{{{SP}}}[{RI}]))", "{{handler}}")],
                unit="percentunit", stack=True, desc="Seconds of handler time per second of wall time."))
    P.append(ts(L, "Subscribe latency p95 by stage (new subscriptions)",
                by_quantile("nspanel_mqtt_subscribe_latency_seconds", "stage", SP + ',cause="subscribe"'), unit="s",
                desc="queued → subscribe sent, suback → SUBACK received, data → retained value received, total → end to end."))
    P.append(ts(L, "Subscribe latency p95 by stage (after reconnect)",
                by_quantile("nspanel_mqtt_subscribe_latency_seconds", "stage", SP + ',cause="reconnect"'), unit="s"))
    P.append(ts(L, "publish() duration", quantiles("nspanel_mqtt_publish_duration_seconds", "", SP, ""), unit="s"))
    P.append(ts(L, "MQTT connects, disconnects, publish failures (per hour)", [
        target(f"sum by (panel) (increase(nspanel_mqtt_connects_total{{{SP}}}[1h]))", "{{panel}} connects"),
        target(f"sum by (panel) (increase(nspanel_mqtt_disconnects_total{{{SP}}}[1h]))", "{{panel}} disconnects", "B"),
        target(f"sum by (panel, reason) (increase(nspanel_mqtt_publish_failures_total{{{SP}}}[1h]))", "{{panel}} publish failed ({{reason}})", "C"),
    ], bars=True, legend_calcs=("sum",)))

    P.append(ts(L, "MQTT disconnects by reason (per hour)",
                [target(f"sum by (reason) (increase(nspanel_mqtt_disconnects_by_reason_total{{{SP}}}[1h])) > 0", "{{reason}}")], bars=True, stack=True,
                legend_calcs=("max", "lastNotNull"), desc="Rolling one-hour count. Failed attempts to connect are included."))
    P.append(ts(L, "Length of the last MQTT connection", [target(f"max by (panel) (nspanel_mqtt_last_connection_seconds{{{SP}}})", "{{panel}}")], unit="s",
                legend_calcs=("min", "lastNotNull"), desc="How long the last connection that came up lasted before it dropped. 0 until one has dropped since boot."))

    P.append(row(L, "MQTT subscriptions and delivery"))
    P.append(ts(L, "Messages received/s", [
        target(f"sum by (panel) (rate(nspanel_mqtt_messages_received_total{{{SP}}}[{RI}]))", "{{panel}} received"),
        target(f"sum by (panel) (rate(nspanel_mqtt_state_coalesced_total{{{SP}}}[{RI}]))", "{{panel}} coalesced", "B"),
        target(f"sum by (panel) (rate(nspanel_mqtt_replays_skipped_total{{{SP}}}[{RI}]))", "{{panel}} replays skipped", "C")], unit="reqps",
        desc="Coalesced: a state value replaced by a newer one before it was delivered. Replays skipped: retained values after a reconnect that had not changed."))
    P.append(ts(L, "Messages dropped (per hour)",
                [target(f"sum by (panel, reason) (increase(nspanel_mqtt_messages_dropped_total{{{SP}}}[1h]))", "{{panel}} {{reason}}")], bars=True,
                legend_calcs=("max", "lastNotNull"), desc="Should stay at 0. Too large, cut short by a disconnect, or no room in the command queue."))
    P.append(ts(L, "Waiting for delivery", [target(f"max by (panel, kind) (nspanel_mqtt_deliveries_pending{{{SP}}})", "{{panel}} {{kind}}")],
                legend_calcs=("max", "lastNotNull"), desc="Messages received and not yet handed to their holders. A growing value means mqtt_dispatch is behind."))
    P.append(ts(L, "Subscriptions", [
        target(f"max by (panel, state) (nspanel_mqtt_subscriptions{{{SP}}})", "{{panel}} {{state}}"),
        target(f"max by (panel) (nspanel_mqtt_subscription_holders{{{SP}}})", "{{panel}} holders", "B")], legend_calcs=("max", "lastNotNull"),
        desc="Filters subscribed at the broker, and the handles held on them. Lingering: released, but kept for 60 s in case they are wanted again."))
    P.append(ts(L, "Subscribe requests (per hour)",
                [target(f"sum by (panel, op) (increase(nspanel_mqtt_subscribe_requests_total{{{SP}}}[1h]))", "{{panel}} {{op}}")], bars=True,
                legend_calcs=("max", "lastNotNull"), desc="SUBSCRIBE and UNSUBSCRIBE packets, retries included."))
    P.append(ts(L, "Subscribe retries and timeouts (per hour)", [
        target(f"sum by (panel, op) (increase(nspanel_mqtt_subscribe_retries_total{{{SP}}}[1h]))", "{{panel}} {{op}} retries"),
        target(f"sum by (panel, op) (increase(nspanel_mqtt_subscribe_timeouts_total{{{SP}}}[1h]))", "{{panel}} {{op}} timeouts", "B")], bars=True,
        legend_calcs=("max", "lastNotNull"), desc="Timeout: no ack within 60 s. Retry: sent again after a failed send, a rejection or a timeout."))
    P.append(ts(L, "State cache size", [target(f"max by (panel) (nspanel_mqtt_cache_bytes{{{SP}}})", "{{panel}}")], unit="bytes", w=8,
                legend_calcs=("max", "lastNotNull"), desc="The last value of every state topic something holds, or held in the last 60 s."))
    P.append(ts(L, "State cache entries", [target(f"max by (panel) (nspanel_mqtt_cache_entries{{{SP}}})", "{{panel}}")], w=8,
                legend_calcs=("max", "lastNotNull")))
    P.append(ts(L, "Peak dispatch stack by handler", [target(f"max by (panel, handler) (nspanel_mqtt_handler_stack_peak_bytes{{{SP}}}) > 0", "{{panel}} {{handler}}")],
                unit="bytes", w=8, legend_calcs=("lastNotNull",),
                desc="Stack mqtt_dispatch had used when this handler pushed it to a new peak. Handlers that never set a peak are not drawn."))

    P.append(row(L, "MQTT async publish"))
    P.append(ts(L, "Queued to published", quantiles("nspanel_mqtt_publish_async_wait_seconds", "", SP, ""), unit="s", w=8,
                desc="From publish_async() queueing a message to the publish returning: the delay it takes off its callers."))
    P.append(ts(L, "Messages never sent (per hour)",
                [target(f"sum by (panel, reason) (increase(nspanel_mqtt_publish_async_dropped_total{{{SP}}}[1h]))", "{{panel}} {{reason}}")], bars=True, w=8,
                legend_calcs=("max", "lastNotNull"), desc="full: no room in the queue. stale: queued longer than its deadline. disconnected, nomem: as named."))
    P.append(ts(L, "Async queue high-water", [target(f"max by (panel) (nspanel_mqtt_publish_async_queue_high_water{{{SP}}})", "{{panel}}")], w=8,
                legend_calcs=("max", "lastNotNull"), steps=[("green", None), ("orange", 16)], desc="Most messages waiting at once since boot. The queue holds 16."))

    P.append(row(L, "Timers (esp_timer task)"))
    P.append(ts(L, "esp_timer callback p95 by callback", by_quantile("nspanel_esp_timer_callback_duration_seconds", "callback", SP), unit="s",
                desc="All esp_timer callbacks share one task with the Wi-Fi driver's timers. status_update publishes over MQTT from here (FIXES_PENDING.md)."))
    P.append(ts(L, "esp_timer callback p99 by callback",
                by_quantile("nspanel_esp_timer_callback_duration_seconds", "callback", SP, 0.99), unit="s"))

    P.append(row(L, "Network and clock"))
    P.append(ts(L, "RSSI", [target(f"max by (panel) (nspm_panel_wifi_rssi_dbm{{{S}}})", "{{panel}}")], unit="dBm", min0=False,
                legend_calcs=("min", "mean", "lastNotNull")))
    P.append(ts(L, "Wi-Fi disconnects by reason (per hour)",
                [target(f"sum by (reason) (increase(nspanel_wifi_disconnects_total{{{SP}}}[1h]))", "{{reason}}")], bars=True, stack=True,
                legend_calcs=("sum",)))
    P.append(ts(L, "Time in modem sleep", [target(
        f'sum by (panel) (rate(nspanel_wifi_power_save_seconds_total{{{SP},mode="modem_sleep"}}[{RI}])) / sum by (panel) (rate(nspanel_wifi_power_save_seconds_total{{{SP}}}[{RI}]))',
        "{{panel}}")], unit="percentunit", desc="Fraction of time the radio sleeps between beacons (screensaver). Compare with temperature and latency for PR #58.",
        legend_calcs=("mean", "lastNotNull")))
    P.append(ts(L, "Temperature", [target(f"max by (panel) (nspm_panel_temperature_celsius{{{S}}})", "{{panel}}")], unit="celsius", min0=False,
                legend_calcs=("min", "max", "lastNotNull")))
    P.append(ts(L, "Power-save set failures (per hour)",
                [target(f"sum by (panel) (increase(nspanel_wifi_power_save_set_failures_total{{{SP}}}[1h]))", "{{panel}}")], bars=True, w=8,
                desc="esp_wifi_set_ps() calls that failed when the screensaver switched modem sleep on or off.", legend_calcs=("sum",)))

    P.append(ts(L, "Access point changes, Ethernet link losses (per hour)", [
        target(f"sum by (panel, reason) (increase(nspanel_wifi_ap_changes_total{{{SP}}}[1h]))", "{{panel}} {{reason}}"),
        target(f"sum by (panel) (increase(nspanel_eth_link_downs_total{{{SP}}}[1h]))", "{{panel}} Ethernet link lost", "B")], bars=True, w=8,
        legend_calcs=("max", "lastNotNull"),
        desc="Stalled: the panel left an access point the gateway did not answer through. Roamed: another one was much stronger."))
    P.append(ts(L, "Clock sets (per hour)", [target(f"sum by (panel, source) (increase(nspanel_clock_sets_total{{{SP}}}[1h]))", "{{panel}} {{source}}")],
                bars=True, w=8, legend_calcs=("max", "lastNotNull"), desc="Every time SNTP or the manager set the wall clock."))

    P.append(row(L, "Logging and memory"))
    P.append(ts(L, "Log call duration", quantiles("nspanel_log_call_duration_seconds", "", SP, ""), unit="s", w=8))
    P.append(ts(L, "Serial write per log line", quantiles("nspanel_log_serial_write_duration_seconds", "", SP, ""), unit="s", w=8,
                desc="Only non-zero while serial echo is on (MQTT down, per PR #60)."))
    P.append(ts(L, "Log lines dropped/min", [
        target(f"sum by (panel) (rate(nspanel_log_lines_dropped_total{{{SP}}}[{RI}])) * 60", "{{panel}} dropped/min"),
    ], w=8, legend_calcs=("max", "mean")))
    P.append(ts(L, "Internal heap free", [target(f"min by (panel) (nspanel_heap_free_bytes{{{SP},pool=\"internal\"}})", "{{panel}} free"),
                                          target(f"min by (panel) (nspanel_heap_min_free_bytes{{{SP},pool=\"internal\"}})", "{{panel}} min since boot", "B"),
                                          target(f"min by (panel) (nspanel_heap_largest_free_block_bytes{{{SP},pool=\"internal\"}})", "{{panel}} largest free block", "C"),
                                          target(f"min by (panel) (nspanel_heap_window_min_free_bytes{{{SP},pool=\"internal\"}})", "{{panel}} low point per scrape", "D")],
                unit="bytes", min0=False, legend_calcs=("min", "lastNotNull"),
                desc="Internal RAM only (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT, as the status report's heap_used_pct). "
                     "Every allocation under 16 KB comes from it; the largest free block is what decides whether one fits. "
                     "'Low point per scrape' is the lowest free heap since the previous scrape, so it shows which moments dip; 'min since boot' never recovers."))
    P.append(ts(L, "Log queue high-water", [target(f"max by (panel) (nspanel_log_queue_high_water{{{SP}}})", "{{panel}}")],
                legend_calcs=("max", "lastNotNull"), steps=[("green", None), ("orange", 16)],
                desc="Highest number of log lines waiting since boot. The queue holds 16 (main.cpp:202); at 16, lines are being dropped."))
    P.append(ts(L, "Heap used by pool", [target(
        f"1 - max by (panel, pool) (nspanel_heap_free_bytes{{{SP}}}) / max by (panel, pool) (nspanel_heap_size_bytes{{{SP}}})", "{{panel}} {{pool}}")],
        unit="percentunit", w=24, h=7, legend_calcs=("max", "lastNotNull"),
        desc="Used fraction of each heap pool. Internal should match the status report's heap_used_pct; PSRAM is the large, mostly idle pool."))

    P.append(ts(L, "Failed allocations by pool (per hour)",
                [target(f"sum by (panel, pool) (increase(nspanel_heap_alloc_failures_total{{{SP}}}[1h]))", "{{panel}} {{pool}}")], bars=True,
                legend_calcs=("max", "lastNotNull"), desc="Rolling one-hour count, by the pool the request was for. Compare with the largest free block."))
    P.append(ts(L, "Size of the last failed allocation", [target(f"max by (panel) (nspanel_heap_alloc_failure_last_size_bytes{{{SP}}}) > 0", "{{panel}}")],
                unit="bytes", legend_calcs=("max", "lastNotNull"), desc="Not drawn until an allocation has failed since boot."))

    P.append(row(L, "config.json (LittleFS)"))
    P.append(stat(L, "Boot load", f"max by (panel) (nspanel_config_load_state{{{SP}}})", w=4, legend="{{panel}}",
                  steps=[("green", None), ("orange", 1), ("red", 2)],
                  mappings=[{"type": "value", "options": {"0": {"text": "loaded"}, "1": {"text": "missing"}, "2": {"text": "unreadable"}}}],
                  desc="What the panel found when it read config.json at boot. Unreadable: the file is kept, and saves are refused until the setup page saves."))
    P.append(stat(L, "Writes (24h)", f'sum by (panel) (increase(nspanel_config_saves_total{{{SP},outcome="written"}}[24h]))', w=4, decimals=0,
                  legend="{{panel}}"))
    P.append(stat(L, "Skipped as unchanged (24h)", f'sum by (panel) (increase(nspanel_config_saves_total{{{SP},outcome="unchanged"}}[24h]))', w=4,
                  decimals=0, legend="{{panel}}"))
    P.append(stat(L, "Failed or refused (24h)",
                  f'sum by (panel) (increase(nspanel_config_saves_total{{{SP},outcome=~"refused_unreadable|lock_timeout|failed"}}[24h]))', w=4,
                  decimals=0, legend="{{panel}}", steps=[("green", None), ("red", 1)]))
    P.append(stat(L, "Bytes written (24h)", f"sum by (panel) (increase(nspanel_config_written_bytes_total{{{SP}}}[24h]))", unit="bytes", w=4,
                  legend="{{panel}}", desc="What reached flash. LittleFS wear-levels over 143 × 4 KB blocks."))
    P.append(stat(L, "File size", f"max by (panel) (nspanel_config_file_bytes{{{SP}}})", unit="bytes", w=4, legend="{{panel}}",
                  desc="Size of the last successful write; 0 until the panel has written since boot."))
    P.append(ts(L, "Saves by outcome (per hour)",
                [target(f"sum by (outcome) (increase(nspanel_config_saves_total{{{SP}}}[1h]))", "{{outcome}}")], bars=True, stack=True,
                legend_calcs=("sum",),
                desc="Every save_config() call: written, unchanged (nothing changed, not written), refused_unreadable, lock_timeout, failed."))
    P.append(ts(L, "Writes by caller (per hour)",
                [target(f'sum by (caller) (increase(nspanel_config_saves_total{{{SP},outcome="written"}}[1h]))', "{{caller}}")], bars=True, stack=True,
                legend_calcs=("sum",),
                desc="What asked for each write that reached flash: look (a look chosen on the panel or sent by the manager), look_confirmed "
                     "(the manager confirmed it), buttons, us_layout, panel_name, timers, firmware_update, gui_update, command, web_ui, boot_defaults."))
    P.append(ts(L, "Write time", quantiles("nspanel_config_write_duration_seconds", "", SP, ""), unit="s",
                desc="fopen() to fclose() of each write. The caller's task waits this long; tens of ms is normal, hundreds with a LittleFS erase."))

    P.append(row(L, "Task stacks"))
    P.append(ts(L, "Lowest stack headroom", [target(
        f"bottomk(10, min by (panel, task) (nspanel_task_stack_unused_bytes{{{SP}}}))", "{{panel}} {{task}}")],
        unit="bytes", w=16, h=9, legend_calcs=("min", "lastNotNull"), steps=[("red", None), ("orange", 512), ("green", 1024)],
        desc="Bytes of a task's stack never used (its high-water mark), the ten tasks closest to overflowing. "
             "Under 512 B is at risk. Only goes down until the task is restarted."))
    P.append(table(L, "Stack headroom by task", [
        target(f"min by (panel, task, mem) (nspanel_task_stack_unused_bytes{{{SP}}})", "", "A", True, "table")],
        w=8, h=9, desc="Current unused stack per task.",
        transformations=[{"id": "organize", "options": {"excludeByName": {"Time": True}, "renameByName": {"Value": "unused bytes"}}},
                         {"id": "sortBy", "options": {"sort": [{"field": "unused bytes"}]}}]))
    P.append(ts(L, "Task count and stack scan time", [
        target(f"max by (panel) (nspanel_tasks{{{SP}}})", "{{panel}} tasks"),
        target(f"max by (panel) (nspanel_task_scan_seconds{{{SP}}})", "{{panel}} scan time", "B")],
        w=24, h=6, min0=True, legend_calcs=("max", "lastNotNull"),
        desc="Tasks in the system, and how long the scrape spent reading their stacks (the scan briefly suspends the scheduler)."))

    P.append(row(L, "Last firmware update"))
    P.append(ts(L, "Time by phase", [target(f"max by (panel, phase) (nspanel_firmware_update_last_phase_milliseconds{{{SP}}})", "{{panel}} {{phase}}")],
                unit="ms", legend_calcs=("lastNotNull",),
                desc="In order: erase (the inactive slot), connect, transfer (download and flash writes), finish (verify, switch partition). Kept across reboots."))
    P.append(ts(L, "Image size", [target(f"max by (panel) (nspanel_firmware_update_last_image_bytes{{{SP}}})", "{{panel}}")], unit="bytes", min0=False,
                legend_calcs=("lastNotNull",)))

    P.append(collapsed_row(L, "Nextion serial window (idle on LVGL firmware)", lambda: [
        ts(L, "Commands/s", [target(f"sum by (panel) (rate(nspanel_nextion_commands_total{{{SP}}}[{RI}]))", "{{panel}}")], unit="reqps"),
        ts(L, "Errors, missing and unexpected replies (per hour)", [
            target(f"sum by (panel) (increase(nspanel_nextion_command_errors_total{{{SP}}}[1h]))", "{{panel}} errors"),
            target(f"sum by (panel, reason) (increase(nspanel_nextion_commands_unanswered_total{{{SP}}}[1h]))", "{{panel}} unanswered ({{reason}})", "B"),
            target(f"sum by (panel) (increase(nspanel_nextion_unsolicited_replies_total{{{SP}}}[1h]))", "{{panel}} unsolicited", "C"),
            target(f"sum by (panel) (increase(nspanel_nextion_window_resets_total{{{SP}}}[1h]))", "{{panel}} window resets", "D")], bars=True,
            legend_calcs=("max", "lastNotNull")),
        ts(L, "Wait for room p95 by class", by_quantile("nspanel_nextion_window_wait_seconds", "class", SP), unit="s",
           desc="Time a write waited for room in the display's buffer. Bulk writes are album art."),
        ts(L, "Waits and timeouts (per hour)", [
            target(f"sum by (panel) (increase(nspanel_nextion_window_waits_total{{{SP}}}[1h]))", "{{panel}} waits"),
            target(f"sum by (panel) (increase(nspanel_nextion_window_wait_timeouts_total{{{SP}}}[1h]))", "{{panel}} timeouts", "B")], bars=True,
            legend_calcs=("max", "lastNotNull")),
        ts(L, "Window and bytes in flight", [
            target(f"max by (panel, class) (nspanel_nextion_window_bytes{{{SP}}})", "{{panel}} window ({{class}})"),
            target(f"max by (panel) (nspanel_nextion_window_inflight_bytes{{{SP}}})", "{{panel}} in flight", "B")], unit="bytes",
            legend_calcs=("max", "lastNotNull")),
        ts(L, "Longest wait since boot", [target(f"max by (panel) (nspanel_nextion_window_wait_max_milliseconds{{{SP}}})", "{{panel}}")], unit="ms",
           legend_calcs=("lastNotNull",)),
    ]))

    P.append(collapsed_row(L, "Voice recorder (custom_pcb panels)", lambda: [
        ts(L, "Recordings (per hour)", [
            target(f"sum by (outcome) (increase(nspanel_voice_recordings_total{{{SP}}}[1h]))", "{{outcome}}"),
            target(f"sum(increase(nspanel_voice_recordings_limit_total{{{SP}}}[1h]))", "hit the length limit", "B")], bars=True,
            legend_calcs=("max", "lastNotNull"), desc="How each recording ended. A recording that hit the length limit also counts under its outcome."),
        ts(L, "Recorded audio (per hour)", [target(f"sum by (panel) (increase(nspanel_voice_recorded_seconds_total{{{SP}}}[1h]))", "{{panel}}")], unit="s",
           bars=True, legend_calcs=("max", "lastNotNull")),
        ts(L, "Downloads by status (per hour)", [target(f"sum by (status) (increase(nspanel_voice_http_requests_total{{{SP}}}[1h]))", "{{status}}")],
           bars=True, w=8, legend_calcs=("max", "lastNotNull")),
        ts(L, "Bytes served/s", [target(f"sum by (panel) (rate(nspanel_voice_http_bytes_total{{{SP}}}[{RI}]))", "{{panel}}")], unit="Bps", w=8),
        ts(L, "Problems (per hour)", [
            target(f"sum by (panel) (increase(nspanel_voice_announce_failures_total{{{SP}}}[1h]))", "{{panel}} announce failed"),
            target(f"sum by (panel) (increase(nspanel_voice_http_aborted_total{{{SP}}}[1h]))", "{{panel}} download aborted", "B"),
            target(f"sum by (panel) (increase(nspanel_voice_sink_overruns_total{{{SP}}}[1h]))", "{{panel}} sink overrun", "C")], bars=True, w=8,
            legend_calcs=("max", "lastNotNull")),
    ]))

    P.append(collapsed_row(L, "Screen recorder (custom_pcb panels)", lambda: [
        ts(L, "Frames/s by result", [target(f"sum by (result) (rate(nspanel_screencast_frames_total{{{SP}}}[{RI}]))", "{{result}}")], unit="fps",
           desc="sent: reached the client. skipped: shown but not encoded. torn: the display moved on mid-read. dropped: encoded, then lost to a slow client."),
        ts(L, "JPEG encode time", quantiles("nspanel_screencast_encode_duration_seconds", "", SP, ""), unit="s"),
        ts(L, "Buffer swap wait", quantiles("nspanel_screencast_swap_wait_seconds", "", SP, ""), unit="s",
           desc="How long the display waited for the encoder to let go of a buffer (at most 30 ms)."),
        ts(L, "Bytes sent/s", [target(f"sum by (panel) (rate(nspanel_screencast_bytes_total{{{SP}}}[{RI}]))", "{{panel}}")], unit="Bps"),
        ts(L, "Send stalls (per hour)", [target(f"sum by (panel) (increase(nspanel_screencast_send_stalls_total{{{SP}}}[1h]))", "{{panel}}")], bars=True,
           legend_calcs=("max", "lastNotNull"), desc="Sends that took over 200 ms."),
        ts(L, "Streaming", [target(f"max by (panel) (nspanel_screencast_active{{{SP}}})", "{{panel}}")], legend_calcs=("lastNotNull",),
           desc="1 while a client is streaming."),
    ]))

    P.append(collapsed_row(L, "Heap diagnostics (heap-hook builds only)", lambda: [
        ts(L, "Live bytes by class", [target(f"sum by (panel, class) (nspanel_heap_alloc_live_bytes{{{SP}}})", "{{panel}} {{class}}")], unit="bytes",
           legend_calcs=("max", "lastNotNull"),
           desc="As requested by live allocations. movable: malloc()/new in internal RAM. pinned: explicit capabilities, internal RAM. psram: in PSRAM."),
        ts(L, "Live allocations by class", [target(f"sum by (panel, class) (nspanel_heap_alloc_live_count{{{SP}}})", "{{panel}} {{class}}")],
           legend_calcs=("max", "lastNotNull")),
        ts(L, "Movable internal bytes by size bucket",
           [target(f'sum by (panel, le) (nspanel_heap_alloc_live_bytes{{{SP},class="movable"}})', "{{panel}} up to {{le}} B")], unit="bytes",
           legend_calcs=("max", "lastNotNull"), desc="The buckets are separate, not cumulative as in a Prometheus histogram."),
        ts(L, "Allocations/s by class", [target(f"sum by (panel, class) (rate(nspanel_heap_alloc_total{{{SP}}}[{RI}]))", "{{panel}} {{class}}")], unit="cps"),
        ts(L, "Movable bytes at the heap's low point, by threshold",
           [target(f'max by (panel, threshold) (nspanel_heap_movable_at_low_bytes{{{SP},window="boot"}})', "{{panel}} over {{threshold}} B")], unit="bytes",
           legend_calcs=("lastNotNull",),
           desc="What a CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL of that value would have taken off internal RAM at its lowest since boot."),
        ts(L, "Internal heap free at the low point",
           [target(f"min by (panel, window) (nspanel_heap_free_at_low_bytes{{{SP}}})", "{{panel}} since {{window}}")], unit="bytes",
           legend_calcs=("min", "lastNotNull")),
        ts(L, "Tracking table", [
            target(f"max by (panel) (nspanel_heap_hook_table_entries{{{SP}}})", "{{panel}} entries"),
            target(f"max by (panel) (nspanel_heap_hook_table_capacity{{{SP}}})", "{{panel}} capacity", "B"),
            target(f"max by (panel) (nspanel_heap_hook_active{{{SP}}})", "{{panel}} active", "C")], legend_calcs=("max", "lastNotNull"),
            desc="Active is 0 if the table could not be allocated."),
        ts(L, "What the tracking missed (per hour)", [
            target(f"sum by (panel) (increase(nspanel_heap_hook_table_overflow_total{{{SP}}}[1h]))", "{{panel}} table full"),
            target(f"sum by (panel) (increase(nspanel_heap_hook_unknown_free_total{{{SP}}}[1h]))", "{{panel}} unknown free", "B"),
            target(f"sum by (panel) (increase(nspanel_heap_hook_skipped_cache_off_total{{{SP}}}[1h]))", "{{panel}} flash cache off", "C"),
            target(f"sum by (panel) (increase(nspanel_heap_hook_early_total{{{SP}}}[1h]))", "{{panel}} before the table", "D"),
            target(f"sum by (panel) (increase(nspanel_heap_hook_reuse_total{{{SP}}}[1h]))", "{{panel}} pointer reused", "E")], bars=True,
            legend_calcs=("max", "lastNotNull"), desc="Live totals drift by these."),
    ]))

    return dashboard("nspanel-panel", "NSPanel: Panel detail", P, [datasource_var(), var],
                     "Per-panel internals from the panel's own /metrics (metrics firmware only), plus manager-side status-report values.",
                     [{"title": "Fleet & Manager", "type": "link", "url": "/d/nspanel-fleet", "keepTime": True, "includeVars": False, "icon": "dashboard"}])


if __name__ == "__main__":
    for d in (fleet(), panel_detail()):
        (OUT / f"{d['uid']}.json").write_text(json.dumps(d, indent=2) + "\n")
        print("wrote", OUT / f"{d['uid']}.json", len(d["panels"]), "panels")
