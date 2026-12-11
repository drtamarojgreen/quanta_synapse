// reviewHtml: a self-contained HTML page for reviewing the knowledge base
// (kb_review html FILE). It needs no server and loads nothing from the
// network: the review data is embedded as JSON and rendered by a small
// script. All knowledge base text is inserted with textContent, never as
// HTML, so content that looks like markup or script is shown, not run.

#include "knowledge_base/Review.h"

#include <string>

namespace quanta::kb {

namespace {

std::string escapeHtml(const std::string& s) {
    std::string out;
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out += c;
        }
    }
    return out;
}

// JSON inside <script>: "</" would end the element early.
std::string scriptSafe(const std::string& json) {
    std::string out;
    for (size_t i = 0; i < json.size(); ++i) {
        if (json[i] == '<' && i + 1 < json.size() && json[i + 1] == '/') out += "<\\";
        else out += json[i];
    }
    return out;
}

const char* kStyle = R"CSS(
:root { --bg:#fafaf9; --fg:#1c1917; --muted:#57534e; --card:#ffffff; --line:#e7e5e4; --accent:#1d4ed8;
        --high:#b91c1c; --medium:#b45309; --low:#4d7c0f; --chip:#f5f5f4; }
@media (prefers-color-scheme: dark) {
  :root { --bg:#1c1917; --fg:#f5f5f4; --muted:#a8a29e; --card:#292524; --line:#44403c; --accent:#93c5fd;
          --high:#fca5a5; --medium:#fcd34d; --low:#bef264; --chip:#44403c; } }
* { box-sizing:border-box; }
body { margin:0; font:14px/1.5 system-ui, sans-serif; background:var(--bg); color:var(--fg); }
header, main { max-width:1200px; margin:auto; padding:0 16px; }
header { padding-top:20px; }
h1 { font-size:20px; margin:0 0 4px; } h2 { font-size:16px; } .muted { color:var(--muted); }
.cards { display:grid; grid-template-columns:repeat(auto-fit,minmax(150px,1fr)); gap:10px; margin:12px 0; }
.card { background:var(--card); border:1px solid var(--line); border-radius:8px; padding:10px 12px; }
.card b { display:block; font-size:22px; }
nav { display:flex; gap:4px; flex-wrap:wrap; border-bottom:1px solid var(--line); margin:16px 0 12px; }
nav button { background:none; border:0; border-bottom:2px solid transparent; padding:8px 12px; color:var(--muted);
             font:inherit; cursor:pointer; }
nav button[aria-selected=true] { color:var(--fg); border-color:var(--accent); }
.controls { display:flex; gap:8px; flex-wrap:wrap; margin-bottom:10px; }
input, select { font:inherit; padding:6px 8px; border:1px solid var(--line); border-radius:6px; background:var(--card);
                color:var(--fg); }
input[type=search] { flex:1; min-width:180px; }
.table-wrap { overflow-x:auto; margin-bottom:40px; }
table { border-collapse:collapse; width:100%; background:var(--card); }
th, td { text-align:left; padding:6px 8px; border-bottom:1px solid var(--line); vertical-align:top; }
th { font-weight:600; color:var(--muted); white-space:nowrap; }
.finding { background:var(--card); border:1px solid var(--line); border-left-width:4px; border-radius:6px;
           padding:10px 12px; margin-bottom:8px; }
.finding.high { border-left-color:var(--high); } .finding.medium { border-left-color:var(--medium); }
.finding.low { border-left-color:var(--low); }
.sev { font-size:12px; font-weight:600; text-transform:uppercase; margin-right:6px; }
.sev.high { color:var(--high); } .sev.medium { color:var(--medium); } .sev.low { color:var(--low); }
code, pre { font:12px ui-monospace, monospace; background:var(--chip); border-radius:4px; }
pre { padding:6px 8px; margin:6px 0 0; white-space:pre-wrap; word-break:break-all; }
.chip { display:inline-block; background:var(--chip); border-radius:10px; padding:0 8px; margin:1px; font-size:12px; }
details summary { cursor:pointer; } .hidden { display:none; }
)CSS";

const char* kScript = R"JS(
const data = JSON.parse(document.getElementById('review-data').textContent);
const el = (tag, attrs = {}, ...children) => {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs)) { if (k === 'class') e.className = v; else e.setAttribute(k, v); }
  for (const c of children) e.append(c instanceof Node ? c : document.createTextNode(c ?? ''));
  return e;
};
const chips = list => { const s = el('span'); (list || []).forEach(t => s.append(el('span', {class: 'chip'}, t))); return s; };
const num = v => v === undefined || v === null || v === '' ? '' : String(Math.round(v * 10) / 10);

document.querySelectorAll('nav button').forEach((b, _, all) => b.addEventListener('click', () => {
  all.forEach(x => x.setAttribute('aria-selected', x === b));
  document.querySelectorAll('section[data-tab]').forEach(s => s.classList.toggle('hidden', s.dataset.tab !== b.dataset.tab));
}));

const sev = document.getElementById('finding-severity');
function findings() {
  const box = document.getElementById('findings-list');
  box.replaceChildren();
  const rows = data.findings.filter(f => !sev.value || f.severity === sev.value);
  if (!rows.length) box.append(el('p', {class: 'muted'}, 'Nothing needs attention.'));
  for (const f of rows) {
    const card = el('div', {class: 'finding ' + f.severity},
      el('div', {}, el('span', {class: 'sev ' + f.severity}, f.severity), el('code', {}, f.category), ' ', f.title));
    if (f.detail) card.append(el('div', {class: 'muted'}, f.detail));
    f.actions.forEach(a => card.append(el('pre', {}, '$ ' + a)));
    if (f.items.length) card.append(el('details', {}, el('summary', {class: 'muted'}, f.items.length + ' item(s)'), chips(f.items)));
    box.append(card);
  }
}
sev.addEventListener('change', findings);

function options(id, values) {
  const s = document.getElementById(id);
  [...new Set(values.filter(v => v))].sort().forEach(v => s.append(el('option', {value: v}, v)));
  return s;
}
function table(id, rows, columns, filters) {
  const body = document.querySelector('#' + id + ' tbody'), search = document.getElementById(id + '-search');
  const render = () => {
    const q = search.value.toLowerCase();
    body.replaceChildren();
    let n = 0;
    for (const r of rows) {
      if (q && !JSON.stringify(r).toLowerCase().includes(q)) continue;
      if (filters.some(([field, input]) => input.value && String(r[field] ?? '') !== input.value)) continue;
      n++;
      body.append(el('tr', {}, ...columns.map(c => el('td', {}, c(r)))));
    }
    document.getElementById(id + '-count').textContent = n + ' of ' + rows.length;
  };
  search.addEventListener('input', render);
  filters.forEach(([, input]) => input.addEventListener('change', render));
  render();
}
const fold = (title, ...lines) => el('details', {}, el('summary', {}, title), ...lines.filter(Boolean));

table('entries', data.entries,
  [r => el('code', {}, r.id), r => r.kind,
   r => fold(r.title, r.body && el('div', {class: 'muted'}, r.body), r.superseded_by && el('div', {class: 'muted'}, 'superseded by ' + r.superseded_by)),
   r => r.scope, r => chips((r.tags || '').split(',').filter(Boolean)), r => String(r.priority ?? ''), r => r.status,
   r => r.template || r.author || '', r => (r.reviewed_at || r.updated_at || '').slice(0, 10)],
  [['kind', options('entries-kind', data.entries.map(r => r.kind))],
   ['status', options('entries-status', data.entries.map(r => r.status))],
   ['scope', options('entries-scope', data.entries.map(r => r.scope))]]);
table('tasks', data.tasks,
  [r => (r.completed_at || '').slice(0, 16).replace('T', ' '), r => r.project,
   r => fold(r.title, r.summary && el('div', {class: 'muted'}, r.summary), (r.lessons || []).length && el('div', {}, 'Lessons: ', chips(r.lessons))),
   r => r.agent || '', r => r.outcome, r => r.size || '', r => num(r.estimate_minutes), r => num(r.actual_minutes)],
  [['project', options('tasks-project', data.tasks.map(r => r.project))],
   ['outcome', options('tasks-outcome', data.tasks.map(r => r.outcome))],
   ['agent', options('tasks-agent', data.tasks.map(r => r.agent))]]);

function sparkline(values) {
  const ns = 'http://www.w3.org/2000/svg', w = 120, h = 28, svg = document.createElementNS(ns, 'svg');
  svg.setAttribute('width', w); svg.setAttribute('height', h); svg.setAttribute('role', 'img');
  svg.setAttribute('aria-label', 'health trend ' + values.join(', '));
  if (values.length > 1) {
    const line = document.createElementNS(ns, 'polyline');
    line.setAttribute('points', values.map((v, i) => (i * (w - 4) / (values.length - 1) + 2) + ',' + (h - 2 - v / 100 * (h - 4))).join(' '));
    line.setAttribute('fill', 'none'); line.setAttribute('stroke', 'currentColor'); line.setAttribute('stroke-width', '1.5');
    svg.append(line);
  }
  return svg;
}
const health = document.querySelector('#health tbody');
data.sdd.forEach(s => health.append(el('tr', {}, el('td', {}, s.project), el('td', {}, s.outcome),
  el('td', {}, s.health === null ? '-' : num(s.health)), el('td', {}, sparkline(s.history)),
  el('td', {}, (s.recorded_at || '').slice(0, 16).replace('T', ' ')))));
if (!data.sdd.length) health.append(el('tr', {}, el('td', {colspan: 5, class: 'muted'}, 'No SDD runs recorded.')));
const cal = document.querySelector('#calibration tbody');
data.calibration.forEach(c => cal.append(el('tr', {}, el('td', {}, c.agent), el('td', {}, 'x' + c.ratio.toFixed(3)), el('td', {}, String(c.samples)))));
if (!data.calibration.length) cal.append(el('tr', {}, el('td', {colspan: 3, class: 'muted'}, 'Fewer than 5 tasks with estimates per agent.')));
findings();
)JS";

std::string card(const std::string& label, size_t value) {
    return "<div class=\"card\"><b>" + std::to_string(value) + "</b><span class=\"muted\">" + escapeHtml(label) +
           "</span></div>";
}

std::string controls(const std::string& id, const std::vector<std::string>& selects) {
    std::string out = "<div class=\"controls\"><input type=\"search\" id=\"" + id +
                      "-search\" placeholder=\"Search\" aria-label=\"Search " + id + "\">";
    for (const auto& s : selects) {
        out += "<select id=\"" + id + "-" + s + "\" aria-label=\"" + s + "\"><option value=\"\">all " + s +
               "s</option></select>";
    }
    return out + "<span class=\"muted\" id=\"" + id + "-count\"></span></div>";
}

std::string tableHead(const std::string& id, const std::vector<std::string>& headers) {
    std::string out = "<div class=\"table-wrap\"><table id=\"" + id + "\"><thead><tr>";
    for (const auto& h : headers) out += "<th>" + escapeHtml(h) + "</th>";
    return out + "</tr></thead><tbody></tbody></table></div>";
}

}  // namespace

std::string reviewHtml(const ReviewReport& r) {
    size_t high = 0;
    for (const auto& f : r.findings) high += f.severity == "high";
    const std::string title = "Knowledge base review" + (r.project.empty() ? "" : ": " + r.project);
    std::string html;
    html += "<!doctype html>\n<html lang=\"en\"><head><meta charset=\"utf-8\">"
            "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
            "<title>Knowledge Base Review</title><style>";
    html += kStyle;
    html += "</style></head>\n<body><header><h1>" + escapeHtml(title) + "</h1><div class=\"muted\">Generated " +
            escapeHtml(r.generatedAt) + " &middot; stale after " + std::to_string(r.staleDays) +
            " days &middot; resolve findings with the commands shown, then regenerate this page</div></header>\n<main>";
    html += "<div class=\"cards\">" + card("findings", r.findings.size()) + card("high severity", high) +
            card("active entries", r.activeEntries()) + card("tasks", r.tasks.size()) +
            card("projects", r.projects.size()) + card("templates", r.templates.size()) + "</div>";
    html += "<nav role=\"tablist\"><button data-tab=\"findings\" aria-selected=\"true\">Findings</button>"
            "<button data-tab=\"entries\" aria-selected=\"false\">Entries</button>"
            "<button data-tab=\"tasks\" aria-selected=\"false\">Tasks</button>"
            "<button data-tab=\"health\" aria-selected=\"false\">Health &amp; calibration</button></nav>";
    html += "<section data-tab=\"findings\"><div class=\"controls\"><select id=\"finding-severity\" "
            "aria-label=\"severity\"><option value=\"\">all severities</option><option>high</option>"
            "<option>medium</option><option>low</option></select></div><div id=\"findings-list\"></div></section>";
    html += "<section data-tab=\"entries\" class=\"hidden\">" + controls("entries", {"kind", "status", "scope"}) +
            tableHead("entries", {"id", "kind", "title", "scope", "tags", "priority", "status", "source",
                                  "updated / reviewed"}) + "</section>";
    html += "<section data-tab=\"tasks\" class=\"hidden\">" + controls("tasks", {"project", "outcome", "agent"}) +
            tableHead("tasks", {"completed", "project", "title", "agent", "outcome", "size", "estimate (m)",
                                "actual (m)"}) + "</section>";
    html += "<section data-tab=\"health\" class=\"hidden\"><h2>SDD health</h2>" +
            tableHead("health", {"project", "latest run", "health", "trend", "recorded"}) +
            "<h2>Estimate calibration (median actual / estimate)</h2>" +
            tableHead("calibration", {"agent", "ratio", "tasks"}) + "</section></main>\n";
    html += "<script type=\"application/json\" id=\"review-data\">" + scriptSafe(reviewJson(r).dump()) +
            "</script>\n<script>";
    html += kScript;
    html += "</script>\n</body></html>\n";
    return html;
}

}  // namespace quanta::kb
