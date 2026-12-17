// ============================================================================
// WasteLoop backend (C++17)
//
//  * Serves the website (../frontend) on http://localhost:8080
//  * Implements every piece of business logic as a small REST API:
//      - waste classification + routing to a named collector
//      - EcoPoints (held PENDING until the collector confirms)
//      - ONE pickup request per household per day
//      - rewards, redemption, WasteWatch reports, dashboard, voice assistant
//
//  Only dependency: httplib.h (cpp-httplib, single header, MIT licence).
//  State lives in memory (one demo household) and resets when you restart.
// ============================================================================
#include "httplib.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <iostream>
#include <map>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <vector>

// ----------------------------------------------------------------------------
// Tiny JSON helpers (we only need flat request objects and hand-built replies)
// ----------------------------------------------------------------------------
namespace json {

static std::string esc(const std::string& s) {
  std::string o;
  o.reserve(s.size() + 8);
  for (unsigned char c : s) {
    switch (c) {
      case '"':  o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      default:
        if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += static_cast<char>(c);
    }
  }
  return o;
}
static std::string str(const std::string& s) { return "\"" + esc(s) + "\""; }

static void appendUtf8(std::string& out, unsigned cp) {
  if (cp < 0x80) out += static_cast<char>(cp);
  else if (cp < 0x800) { out += static_cast<char>(0xC0 | (cp >> 6)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
  else if (cp < 0x10000) { out += static_cast<char>(0xE0 | (cp >> 12)); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
  else { out += static_cast<char>(0xF0 | (cp >> 18)); out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F)); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
}

// i points at the opening quote; returns the decoded string and leaves i after the closing quote.
static std::string parseString(const std::string& s, size_t& i) {
  std::string out;
  ++i;
  while (i < s.size() && s[i] != '"') {
    if (s[i] == '\\' && i + 1 < s.size()) {
      char e = s[++i];
      switch (e) {
        case 'n': out += '\n'; break;
        case 't': out += '\t'; break;
        case 'r': out += '\r'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'u': {
          auto hex4 = [&](size_t at) { return static_cast<unsigned>(std::strtoul(s.substr(at, 4).c_str(), nullptr, 16)); };
          if (i + 4 < s.size()) {
            unsigned cp = hex4(i + 1);
            i += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 < s.size() && s[i + 1] == '\\' && s[i + 2] == 'u') {
              unsigned lo = hex4(i + 3);
              cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
              i += 6;
            }
            appendUtf8(out, cp);
          }
          break;
        }
        default: out += e;  // \" \\ \/
      }
      ++i;
    } else {
      out += s[i++];
    }
  }
  if (i < s.size()) ++i;
  return out;
}

// Parses {"key":"value","n":123,...} into key -> string (numbers/bools kept as raw text).
static std::map<std::string, std::string> parseFlat(const std::string& s) {
  std::map<std::string, std::string> m;
  size_t i = 0;
  auto ws = [&] { while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i; };
  ws();
  if (i >= s.size() || s[i] != '{') return m;
  ++i;
  while (i < s.size()) {
    ws();
    if (i >= s.size() || s[i] == '}') break;
    if (s[i] != '"') break;
    std::string key = parseString(s, i);
    ws();
    if (i >= s.size() || s[i] != ':') break;
    ++i;
    ws();
    std::string val;
    if (i < s.size() && s[i] == '"') {
      val = parseString(s, i);
    } else {
      size_t st = i;
      while (i < s.size() && s[i] != ',' && s[i] != '}') ++i;
      val = s.substr(st, i - st);
    }
    m[key] = val;
    ws();
    if (i < s.size() && s[i] == ',') ++i;
  }
  return m;
}

}  // namespace json

// ----------------------------------------------------------------------------
// Text helpers
// ----------------------------------------------------------------------------
static std::string trim(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
  return s.substr(a, b - a);
}
static std::string lowerAscii(std::string s) {
  for (auto& c : s) if (static_cast<unsigned char>(c) < 128) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}
static bool isWordChar(unsigned char c) { return c < 128 && (std::isalnum(c) || c == '_'); }
static bool containsWord(const std::string& hay, const std::string& w) {
  size_t pos = 0;
  while ((pos = hay.find(w, pos)) != std::string::npos) {
    bool left = pos == 0 || !isWordChar(static_cast<unsigned char>(hay[pos - 1]));
    bool right = pos + w.size() >= hay.size() || !isWordChar(static_cast<unsigned char>(hay[pos + w.size()]));
    if (left && right) return true;
    ++pos;
  }
  return false;
}
// First n Unicode characters (never cuts a multi-byte character in half).
static std::string utf8Prefix(const std::string& s, size_t n) {
  size_t i = 0, count = 0;
  while (i < s.size() && count < n) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    size_t len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
    i += len;
    ++count;
  }
  std::string out = s.substr(0, std::min(i, s.size()));
  if (i < s.size()) out += "…";
  return out;
}
static std::string makeId(const std::string& prefix) {
  static std::mt19937 rng{std::random_device{}()};
  static const char alphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
  std::uniform_int_distribution<int> pick(0, 35);
  std::string id = prefix + "-";
  for (int i = 0; i < 6; ++i) id += alphabet[pick(rng)];
  return id;
}
static std::string today() {
  std::time_t t = std::time(nullptr);
  std::tm lt{};
#ifdef _WIN32
  localtime_s(&lt, &t);
#else
  localtime_r(&t, &lt);
#endif
  char buf[16];
  std::strftime(buf, sizeof buf, "%Y-%m-%d", &lt);
  return buf;
}

// ----------------------------------------------------------------------------
// Waste categories: what each one earns, where it goes, who collects it
// ----------------------------------------------------------------------------
struct Rule {
  std::string label;
  int rate;  // EcoPoints for 1 kg
  std::string dest, tag, collector;
  std::vector<std::string> keywords;    // substring match (lower-cased ASCII + Tamil/Hindi)
  std::vector<std::string> wholeWords;  // must appear as a whole word
};

static const std::vector<Rule>& rules() {
  static const std::vector<Rule> R = {
      {"Organic", 5, "GreenCycle Composting Unit, 2.1 km away", "tag-organic", "Ravi Kumar — Organic Collection Team",
       {"organic", "food", "kitchen", "vegetable", "fruit", "garden", "leaves", "உணவு", "खाना"}, {}},
      {"E-waste", 22, "CertiRecycle E-Waste Facility, 4.6 km away", "tag-ewaste", "Priya Sharma — CertiRecycle Response Team",
       {"e-waste", "electronic", "mixer", "cable", "charger", "phone", "battery", "grinder", "மின்னணு", "इलेक्ट्रॉनिक"}, {}},
      {"Metal", 15, "Metro Metal Recovery, 3.3 km away", "tag-recycle", "Suresh Iyer — Metro Metal Crew",
       {"metal", "steel", "iron", "aluminium", "aluminum"}, {}},
      {"Plastic", 10, "ReMat Plastics Recycler, 1.8 km away", "tag-recycle", "Anitha Raj — ReMat Collection Team",
       {"plastic", "bottle", "packet", "பிளாஸ்டிக்", "प्लास्टिक", "बोतल"}, {"pet"}},
      {"Cardboard", 8, "PaperLoop Recyclers, 2.9 km away", "tag-recycle", "Karthik M — PaperLoop Pickup Crew",
       {"cardboard", "carton", "box"}, {}},
      {"Paper", 6, "PaperLoop Recyclers, 2.9 km away", "tag-recycle", "Karthik M — PaperLoop Pickup Crew",
       {"paper", "newspaper", "book", "பேப்பர்", "காகிதம்", "कागज"}, {}},
  };
  return R;
}
static const Rule& mixedRule() {
  static const Rule M{"Mixed / General", 4, "Community Sorting Centre, 1.4 km away", "tag-recycle", "Community Sorting Crew", {}, {}};
  return M;
}

static const Rule& classifyOne(const std::string& text) {
  const std::string low = lowerAscii(text);
  for (const auto& r : rules()) {
    for (const auto& k : r.keywords) if (low.find(k) != std::string::npos) return r;
    for (const auto& w : r.wholeWords) if (containsWord(low, w)) return r;
  }
  return mixedRule();
}

// "3 kg paper, plastic bottles and an old mixer" -> ["3 kg paper", "plastic bottles", "an old mixer"]
static std::vector<std::string> splitItems(const std::string& text) {
  std::vector<std::string> out;
  std::string cur;
  const std::string low = lowerAscii(text);
  auto flush = [&] { std::string t = trim(cur); if (!t.empty()) out.push_back(t); cur.clear(); };
  const std::string taAnd = "மற்றும்", hiAnd = "और";
  auto asciiBoundary = [&](size_t idx, bool before) {
    if (before) return idx == 0 || (static_cast<unsigned char>(text[idx - 1]) < 128 && !isWordChar(static_cast<unsigned char>(text[idx - 1])));
    return idx >= text.size() || (static_cast<unsigned char>(text[idx]) < 128 && !isWordChar(static_cast<unsigned char>(text[idx])));
  };
  size_t i = 0;
  while (i < text.size()) {
    char c = text[i];
    if (c == ',' || c == ';' || c == '\n' || c == '&') { flush(); ++i; continue; }
    if (low.compare(i, 3, "and") == 0 && asciiBoundary(i, true) && asciiBoundary(i + 3, false)) { flush(); i += 3; continue; }
    if (text.compare(i, taAnd.size(), taAnd) == 0) { flush(); i += taAnd.size(); continue; }
    if (text.compare(i, hiAnd.size(), hiAnd) == 0 && asciiBoundary(i, true) && asciiBoundary(i + hiAnd.size(), false)) { flush(); i += hiAnd.size(); continue; }
    cur.push_back(c);
    ++i;
  }
  flush();
  if (out.empty()) out.push_back(text);
  return out;
}

// One Rule per distinct category found (duplicates collapse, order of appearance kept).
static std::vector<const Rule*> classifyAll(const std::string& text) {
  std::vector<const Rule*> found;
  for (const auto& seg : splitItems(text)) {
    const Rule* r = &classifyOne(seg);
    bool seen = false;
    for (auto* f : found) if (f->label == r->label) seen = true;
    if (!seen) found.push_back(r);
  }
  return found;
}

static std::string qtyText(const std::string& q) {
  if (q == "lt1") return "< 1 kg";
  if (q == "5-15") return "5–15 kg";
  if (q == "15plus") return "15+ kg";
  return "1–5 kg";
}

static double qtyMultiplier(const std::string& q) {
  if (q == "lt1") return 0.7;
  if (q == "5-15") return 8;
  if (q == "15plus") return 18;
  return 3;  // "1-5" (default)
}

// ----------------------------------------------------------------------------
// Rewards catalogue
// ----------------------------------------------------------------------------
struct Reward { std::string id, icon, name, brand; int cost; };
static const std::vector<Reward>& rewardCatalog() {
  static const std::vector<Reward> R = {
      {"notebook", "📓", "Recycled Notebook Set", "XYZ Stationery", 180},
      {"tote", "🎒", "Canvas Tote Bag", "EarthPack", 220},
      {"pen", "🖊️", "Bamboo Pen Pack", "XYZ Stationery", 90},
      {"grocery", "🛒", "₹200 Grocery Voucher", "FreshMart", 600},
      {"storage", "🧺", "Reusable Storage Set", "HomeEase", 340},
      {"earphones", "🎧", "Wired Earphones", "SoundCore", 750},
      {"cable", "🔌", "USB-C Cable", "CircuitBox", 260},
      {"powerbank", "🔋", "Power Bank 5000mAh", "CircuitBox", 980},
      {"bottle", "🥤", "Steel Water Bottle", "EarthPack", 310},
  };
  return R;
}

// ----------------------------------------------------------------------------
// In-memory state (one demo household)
// ----------------------------------------------------------------------------
struct Record {
  std::string type;       // Pickup | Redeemed | WasteWatch
  std::string label;
  std::string points;     // "+30", "−180" … empty while pending
  std::string id;
  std::string statusKey;  // translation key understood by the frontend
  std::string collector;
  int pending = 0;        // EcoPoints waiting for the collector's confirmation
};
struct State {
  int points = 0, pickups = 0, reports = 0;
  std::string lastPickupDate;  // YYYY-MM-DD of the last accepted pickup request
  std::vector<Record> history; // newest first
};
static State S;
static std::mutex M;

static std::string recordJson(const Record& r) {
  return "{\"type\":" + json::str(r.type) + ",\"label\":" + json::str(r.label) + ",\"points\":" + json::str(r.points) +
         ",\"id\":" + json::str(r.id) + ",\"statusKey\":" + json::str(r.statusKey) + "}";
}
static void reply(httplib::Response& res, int status, const std::string& body) {
  res.status = status;
  res.set_content(body, "application/json; charset=utf-8");
}
static void fail(httplib::Response& res, int status, const std::string& code) {
  reply(res, status, "{\"error\":" + json::str(code) + "}");
}

// Creates a PENDING pickup record (no points yet) and returns its JSON.
static std::string createPickup(const Rule& rule, double mult, const std::string& labelSuffix) {
  int pts = static_cast<int>(std::lround(rule.rate * mult));
  Record rec;
  rec.type = "Pickup";
  rec.label = rule.label + " · " + labelSuffix;
  rec.id = makeId("WL");
  rec.statusKey = "pickup_status_scheduled";
  rec.collector = rule.collector;
  rec.pending = pts;
  S.pickups += 1;
  S.history.insert(S.history.begin(), rec);
  return "{\"trackingId\":" + json::str(rec.id) + ",\"label\":" + json::str(rule.label) + ",\"tag\":" + json::str(rule.tag) +
         ",\"dest\":" + json::str(rule.dest) + ",\"collector\":" + json::str(rule.collector) +
         ",\"pendingPoints\":" + std::to_string(pts) + ",\"statusKey\":\"pickup_status_scheduled\"}";
}

// ----------------------------------------------------------------------------
int main(int argc, char** argv) {
  // Locate the frontend folder (default ../frontend, or pass it as the first argument).
  std::vector<std::string> candidates;
  if (argc > 1) candidates.push_back(argv[1]);
  candidates.insert(candidates.end(), {"../frontend", "frontend", "../../frontend"});
  std::string frontendDir;
  for (const auto& c : candidates)
    if (std::filesystem::exists(std::filesystem::path(c) / "index.html")) { frontendDir = c; break; }
  if (frontendDir.empty()) {
    std::cerr << "Could not find the frontend folder (looked for index.html in ../frontend, ./frontend).\n"
              << "Run the server from the backend/ folder, or pass the frontend path:  wasteloop <path-to-frontend>\n";
    return 1;
  }
  int port = 8080;
  if (const char* p = std::getenv("PORT")) port = std::atoi(p);
  if (argc > 2) port = std::atoi(argv[2]);

  httplib::Server svr;
  svr.set_default_headers({{"Access-Control-Allow-Origin", "*"},
                           {"Access-Control-Allow-Headers", "Content-Type"},
                           {"Access-Control-Allow-Methods", "GET, POST, OPTIONS"},
                           {"Cache-Control", "no-store"}});
  svr.Options(R"(/api/.*)", [](const httplib::Request&, httplib::Response& res) { res.status = 204; });

  // ---- POST /api/pickup : classify (1..n waste types), route, hold points as PENDING ----
  svr.Post("/api/pickup", [](const httplib::Request& req, httplib::Response& res) {
    auto body = json::parseFlat(req.body);
    std::string desc = trim(body["description"]), address = trim(body["address"]);
    if (desc.empty()) return fail(res, 400, "missing_description");
    if (address.empty()) return fail(res, 400, "missing_address");

    std::lock_guard<std::mutex> lock(M);
    if (S.lastPickupDate == today()) return fail(res, 429, "daily_limit");  // one request per day

    const double mult = qtyMultiplier(body["quantity"]);
    const std::string qtyLabel = qtyText(body["quantity"]);
    std::string items;
    for (const Rule* r : classifyAll(desc)) {
      if (!items.empty()) items += ",";
      items += createPickup(*r, mult, qtyLabel);
    }
    S.lastPickupDate = today();
    reply(res, 200, "{\"items\":[" + items + "],\"totalPoints\":" + std::to_string(S.points) + "}");
  });

  // ---- POST /api/confirm : the collector ("third person") confirms -> points are credited ----
  svr.Post("/api/confirm", [](const httplib::Request& req, httplib::Response& res) {
    auto body = json::parseFlat(req.body);
    std::lock_guard<std::mutex> lock(M);
    for (auto& rec : S.history) {
      if (rec.type == "Pickup" && rec.id == body["trackingId"]) {
        if (rec.statusKey == "pickup_status_collected") return fail(res, 409, "already_confirmed");
        int pts = rec.pending;
        S.points += pts;
        rec.pending = 0;
        rec.points = "+" + std::to_string(pts);
        rec.statusKey = "pickup_status_collected";
        return reply(res, 200, "{\"points\":" + std::to_string(pts) + ",\"totalPoints\":" + std::to_string(S.points) +
                                   ",\"collector\":" + json::str(rec.collector) + ",\"statusKey\":\"pickup_status_collected\"}");
      }
    }
    fail(res, 404, "not_found");
  });

  // ---- GET /api/rates : EcoPoints for 1 kg of every waste type ----
  svr.Get("/api/rates", [](const httplib::Request&, httplib::Response& res) {
    std::string out;
    for (const auto& r : rules()) out += "{\"label\":" + json::str(r.label) + ",\"rate\":" + std::to_string(r.rate) + "},";
    out += "{\"label\":" + json::str(mixedRule().label) + ",\"rate\":" + std::to_string(mixedRule().rate) + "}";
    reply(res, 200, "{\"rates\":[" + out + "]}");
  });

  // ---- GET /api/rewards  /  POST /api/redeem ----
  svr.Get("/api/rewards", [](const httplib::Request&, httplib::Response& res) {
    std::lock_guard<std::mutex> lock(M);
    std::string out;
    for (const auto& r : rewardCatalog()) {
      if (!out.empty()) out += ",";
      out += "{\"id\":" + json::str(r.id) + ",\"icon\":" + json::str(r.icon) + ",\"name\":" + json::str(r.name) +
             ",\"brand\":" + json::str(r.brand) + ",\"cost\":" + std::to_string(r.cost) + "}";
    }
    reply(res, 200, "{\"rewards\":[" + out + "],\"balance\":" + std::to_string(S.points) + "}");
  });
  svr.Post("/api/redeem", [](const httplib::Request& req, httplib::Response& res) {
    auto body = json::parseFlat(req.body);
    std::lock_guard<std::mutex> lock(M);
    for (const auto& r : rewardCatalog()) {
      if (r.id != body["rewardId"]) continue;
      if (S.points < r.cost) return fail(res, 400, "insufficient_points");
      S.points -= r.cost;
      Record rec;
      rec.type = "Redeemed";
      rec.label = r.name;
      rec.points = "−" + std::to_string(r.cost);
      S.history.insert(S.history.begin(), rec);
      return reply(res, 200, "{\"redeemed\":" + json::str(r.name) + ",\"totalPoints\":" + std::to_string(S.points) + "}");
    }
    fail(res, 404, "reward_not_found");
  });

  // ---- POST /api/wastewatch : anonymous report, +50 EcoPoints ----
  svr.Post("/api/wastewatch", [](const httplib::Request& req, httplib::Response& res) {
    auto body = json::parseFlat(req.body);
    std::string desc = trim(body["description"]);
    if (desc.empty()) return fail(res, 400, "missing_description");
    std::lock_guard<std::mutex> lock(M);
    const int bonus = 50;
    Record rec;
    rec.type = "WasteWatch";
    rec.label = utf8Prefix(desc, 50);
    rec.id = makeId("WW");
    rec.points = "+" + std::to_string(bonus);
    rec.statusKey = "watch_s2_t";
    S.reports += 1;
    S.points += bonus;
    S.history.insert(S.history.begin(), rec);
    reply(res, 200, "{\"reportId\":" + json::str(rec.id) + ",\"points\":" + std::to_string(bonus) +
                        ",\"totalPoints\":" + std::to_string(S.points) + "}");
  });

  // ---- GET /api/dashboard ----
  svr.Get("/api/dashboard", [](const httplib::Request&, httplib::Response& res) {
    std::lock_guard<std::mutex> lock(M);
    std::string hist;
    for (size_t i = 0; i < S.history.size() && i < 8; ++i) {
      if (i) hist += ",";
      hist += recordJson(S.history[i]);
    }
    reply(res, 200, "{\"points\":" + std::to_string(S.points) + ",\"pickups\":" + std::to_string(S.pickups) +
                        ",\"reports\":" + std::to_string(S.reports) + ",\"history\":[" + hist + "]}");
  });

  // ---- POST /api/assistant : voice/chat intents. Returns an intent; the frontend words it. ----
  svr.Post("/api/assistant", [](const httplib::Request& req, httplib::Response& res) {
    auto body = json::parseFlat(req.body);
    std::string msg = trim(body["message"]);
    if (msg.empty()) return fail(res, 400, "missing_message");
    const std::string low = lowerAscii(msg);
    auto has = [&](const char* w) { return low.find(w) != std::string::npos; };
    std::lock_guard<std::mutex> lock(M);

    // "track my pickup" must not create a new pickup, so tracking is checked first.
    if (has("track") || has("status")) {
      for (const auto& rec : S.history)
        if (rec.type == "Pickup")
          return reply(res, 200, "{\"intent\":\"track\",\"label\":" + json::str(rec.label) + ",\"statusKey\":" + json::str(rec.statusKey) +
                                     ",\"id\":" + json::str(rec.id) + "}");
      return reply(res, 200, "{\"intent\":\"track_none\"}");
    }
    if (has("pickup") || msg.find("கிலோ") != std::string::npos || msg.find("किलो") != std::string::npos) {
      if (S.lastPickupDate == today()) return reply(res, 200, "{\"intent\":\"pickup_limit\"}");
      const Rule& r = classifyOne(msg);
      std::string item = createPickup(r, 3, "voice assistant");  // points stay PENDING until confirmed
      S.lastPickupDate = today();
      // createPickup returned the pickup object; splice it into the assistant reply.
      auto it = json::parseFlat(item);
      return reply(res, 200, "{\"intent\":\"pickup\",\"category\":" + json::str(it["label"]) + ",\"dest\":" + json::str(it["dest"]) +
                                 ",\"collector\":" + json::str(it["collector"]) + ",\"points\":" + it["pendingPoints"] +
                                 ",\"trackingId\":" + json::str(it["trackingId"]) + "}");
    }
    if (has("point") || has("balance")) return reply(res, 200, "{\"intent\":\"points\",\"points\":" + std::to_string(S.points) + "}");
    if (has("reward")) return reply(res, 200, "{\"intent\":\"rewards\",\"points\":" + std::to_string(S.points) + "}");
    if (has("collection")) {
      for (const auto& rec : S.history)
        if (rec.type == "Pickup")
          return reply(res, 200, "{\"intent\":\"track\",\"label\":" + json::str(rec.label) + ",\"statusKey\":" + json::str(rec.statusKey) +
                                     ",\"id\":" + json::str(rec.id) + "}");
      return reply(res, 200, "{\"intent\":\"track_none\"}");
    }
    if (has("unsafe") || has("illegal") || has("dump") || has("report")) return reply(res, 200, "{\"intent\":\"report\"}");
    if (has("remind")) return reply(res, 200, "{\"intent\":\"reminder\"}");
    if (has("organic") || has("plastic") || has("paper") || has("metal") || has("e-waste") || has("electronic") || has("where"))
      return reply(res, 200, "{\"intent\":\"question\"}");
    reply(res, 200, "{\"intent\":\"fallback\"}");
  });

  // ---- POST /api/reset : presenter tool — wipes the demo household (incl. the daily limit) ----
  svr.Post("/api/reset", [](const httplib::Request&, httplib::Response& res) {
    std::lock_guard<std::mutex> lock(M);
    S = State{};
    reply(res, 200, "{\"ok\":true}");
  });

  svr.set_mount_point("/", frontendDir);

  std::cout << "WasteLoop is running ->  http://localhost:" << port << "\n"
            << "Serving frontend from: " << std::filesystem::absolute(frontendDir).string() << "\n"
            << "Press Ctrl+C to stop.\n";
  if (!svr.listen("0.0.0.0", port)) {
    std::cerr << "Could not start on port " << port << " (is it already in use?). Try:  PORT=9000 ./wasteloop\n";
    return 1;
  }
  return 0;
}
