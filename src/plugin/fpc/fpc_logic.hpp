// fpc_logic.hpp - flight plan check (FPC), adapted from VFPC (https://github.com/hpeter2/VFPC, from
// https://github.com/DrFreas/VFPC; analyzeFP.cpp validizeSid and getFails; GPL-3.0): the rules the vACC
// keeps in VFPC's Sid.json, per departure airport and SID. Separate from the SRD check in kwiq_logic.hpp.
// Pure logic (no Windows / EuroScope dependencies), unit-tested in test/test_logic.cpp.
// License: GPL-3.0-or-later
#pragma once

#include "kwiq_logic.hpp"
#include <cstdint>

namespace kwiq::fpc {

// ---- rules -----------------------------------------------------------------------------------
// Core /api/plugin/fpc (plain text), one line per Sid.json condition, in Sid.json's order:
//   FPC|<airport>|<sid>|<suffix>|<direction>|<min_fl>|<max_fl>|<forbidden_fls>|<destinations>|<airways>|<engine>|<navigation>
// <sid> is the SID's first waypoint (SESRU for SESRU1A), or the aerodrome's VOR (ORBB keys every airport's rules on
// it: BGD, BSR, ...); lists are comma separated; empty = no restriction.
// Filters (the condition is only for flights that fit): suffix, destinations (prefixes, OM = any OM..), airways
// (an airway or a run of route elements, e.g. "NAMDI M860 NINVA"; "DCT" = the route has a DCT in it). Checks:
// engine, direction, min_fl, max_fl, forbidden_fls, navigation.
struct Condition {
    std::string suffix;                                 // e.g. 1A
    std::string direction = "ANY";                      // EVEN, ODD or ANY
    int minFl = 0, maxFl = 0;                           // flight levels, 0 = none
    std::vector<int> forbidden;                         // flight levels
    std::vector<std::string> destinations, engines;     // engines: P, T, J, E
    std::vector<std::vector<std::string>> airways;      // each one normalised, as route elements
    std::string navigation;                             // allowed equipment codes, e.g. "LGZ"; empty = any
};
struct AirportRules {
    std::unordered_map<std::string, std::vector<Condition>> sids;           // SID first waypoint (or VOR) -> conditions
    std::vector<std::string> order;                                         // the keys of `sids`, in Core's order
};
using Rules = std::unordered_map<std::string, AirportRules>;                // departure airport -> its rules

inline std::vector<std::string> SplitList(const std::string& s) {
    std::vector<std::string> out;
    for (const auto& p : SplitChar(s, ',')) {
        std::string t = Upper(Trim(p));
        if (!t.empty()) out.push_back(t);
    }
    return out;
}
inline Rules ParseRules(const std::string& body) {
    Rules r;
    for (const auto& line : SplitChar(body, '\n')) {
        auto f = SplitChar(Trim(line), '|');
        if (f.size() < 12 || f[0] != "FPC") continue;
        std::string apt = Upper(Trim(f[1])), sid = Upper(Trim(f[2]));
        if (!IsAirportCode(apt) || sid.empty()) continue;
        Condition c;
        c.suffix = Upper(Trim(f[3]));
        std::string dir = Upper(Trim(f[4]));
        c.direction = dir.empty() ? "ANY" : dir;
        c.minFl = ToInt(Trim(f[5]));                    // ToInt, not atoi: clamped rather than undefined when too big
        c.maxFl = ToInt(Trim(f[6]));
        for (const auto& fl : SplitList(f[7])) c.forbidden.push_back(ToInt(fl));
        c.destinations = SplitList(f[8]);
        for (const auto& a : SplitList(f[9])) {
            auto toks = a == "DCT" ? std::vector<std::string>{ "DCT" } : NormaliseRoute(a);   // DCT alone is an option
            if (!toks.empty()) c.airways.push_back(toks);
        }
        c.engines = SplitList(f[10]);
        c.navigation = Upper(Trim(f[11]));
        auto& ar = r[apt];
        auto& conds = ar.sids[sid];
        if (conds.empty()) ar.order.push_back(sid);
        conds.push_back(std::move(c));
    }
    return r;
}

// ---- the check (VFPC validizeSid) -------------------------------------------------------------
struct Flight {
    std::string origin, destination, route, sid;        // sid: EuroScope's SID name, e.g. SESRU1A
    int rflFt = 0;
    char engine = 0;                                    // EuroScope's engine type: P, T, J, E
    char capability = 0;                                // EuroScope's equipment code
    bool vfr = false;
    std::string firExit;                                // the first FIR exit point on the route: only checked up to it
    std::string exitAirway;                             // EuroScope's airway into firExit (NOLDO B411 SAV passes PAXAT on B411)
};
enum class Fail { Sid, Route, Engine, Direction, Min, Max, Forbidden, Navigation };
// VFPC's tag codes
inline const char* Code(Fail f) {
    switch (f) {
    case Fail::Sid:        return "SID";
    case Fail::Route:      return "RTE";
    case Fail::Engine:     return "ENG";
    case Fail::Direction:  return "E/O";
    case Fail::Min:        return "MIN";
    case Fail::Max:        return "MAX";
    case Fail::Forbidden:  return "FLR";
    case Fail::Navigation: return "NAV";
    }
    return "FPL";
}
// The FPC item shows one failure at a time, cycling through them: e.g. E/O and MAX for an even level above the
// highest allowed one. Each is shown for kCycleMs; nowMs is any millisecond clock (GetTickCount).
constexpr unsigned long long kCycleMs = 2000;
inline const char* CodeAt(const std::vector<Fail>& fails, unsigned long long nowMs) {
    if (fails.empty()) return "";
    return Code(fails[(size_t)((nowMs / kCycleMs) % fails.size())]);
}
struct Result {
    bool checked = false;                               // the departure airport has rules (VFR: always)
    bool vfr = false;
    std::string sidPoint, suffix;                       // sidPoint: whose rules were used
    bool byRoute = false;                               // the SID had no rules (or there was none): found by the route
    bool noSid = false;                                 // the flight plan has no SID set yet
    std::vector<Fail> fails;
    std::vector<std::string> reasons;                   // why, one per fail, in the same order
    std::vector<std::string> notes;                     // what was checked, for Explain FPC result
    std::string checkedTo;                              // the FIR exit point the route was checked up to
    bool Passed() const { return checked && fails.empty(); }
    // VFPC shows the forbidden-level failure in yellow when it is the only one
    bool WarningOnly() const { return fails.size() == 1 && fails[0] == Fail::Forbidden; }
};

inline void Failed(Result& r, Fail f, std::string why) { r.fails.push_back(f); r.reasons.push_back(std::move(why)); }
// The title of each failure in Explain FPC result (as the UK's VFPC: "RTE - Route Validation")
inline const char* Title(Fail f) {
    switch (f) {
    case Fail::Sid:        return "SID";
    case Fail::Route:      return "Route";
    case Fail::Engine:     return "Engine type";
    case Fail::Direction:  return "Level direction";
    case Fail::Min:        return "Minimum level";
    case Fail::Max:        return "Maximum level";
    case Fail::Forbidden:  return "Level not allowed";
    case Fail::Navigation: return "Navigation equipment";
    }
    return "Flight plan";
}

// Every element of `want` in `filed`, one after the other (VFPC: the route string contains it), starting no later
// than `maxStart`: a permitted route that starts before the FIR exit may carry on past it (OKKK's RIDAP M557 TUMAK
// L602 TASMI when the first exit found is TUMAK)
inline bool ContainsRun(const std::vector<std::string>& filed, const std::vector<std::string>& want, size_t maxStart = SIZE_MAX) {
    if (want.empty() || want.size() > filed.size()) return false;
    for (size_t i = 0; i + want.size() <= filed.size() && i <= maxStart; i++)
        if (std::equal(want.begin(), want.end(), filed.begin() + (std::ptrdiff_t)i)) return true;
    return false;
}

// The cruising level's direction. Up to FL410 every 2,000 ft alternates (FL350 odd, FL360 even); above FL410 the
// levels are 4,000 ft apart: FL410, 450, 490 odd, FL430, 470, 510 even. (VFPC's (RFL / 1000) % 2 calls FL430 odd.)
inline bool EvenLevel(int rflFt) {
    int fl = rflFt / 100;
    if (fl > 410) return ((fl - 410) / 20) % 2 == 1;
    return (rflFt / 1000) % 2 == 0;
}

// Does the condition's filters fit the flight? Fills viaDest and viaAirway for Explain.
// `filed` is the whole normalised route and `maxStart` where the route checked ends (its FIR exit)
inline bool Fits(const Condition& c, const std::string& suffix, const std::string& dest, const std::vector<std::string>& filed,
                 bool hasDct, std::string& viaDest, std::string& viaAirway, size_t maxStart = SIZE_MAX) {
    viaDest.clear(); viaAirway.clear();
    if (!c.suffix.empty() && c.suffix != suffix) return false;
    if (!c.destinations.empty()) {
        for (const auto& d : c.destinations) if (dest.compare(0, d.size(), d) == 0) { viaDest = d; break; }
        if (viaDest.empty()) return false;
    }
    if (!c.airways.empty()) {
        for (const auto& a : c.airways) {
            bool hit = (a.size() == 1 && a[0] == "DCT") ? hasDct : ContainsRun(filed, a, maxStart);
            if (hit) { viaAirway = a[0] + (a.size() > 1 ? " ... " + a.back() : ""); break; }
        }
        if (viaAirway.empty()) return false;
    }
    return true;
}

// The checks of the condition that decides (VFPC: the first one whose filters fit)
inline void Apply(const Condition& c, const Flight& f, Result& r) {
    int fl = f.rflFt / 100;
    if (!c.engines.empty()) {
        std::string list;
        bool ok = false;
        for (const auto& e : c.engines) { list += (list.empty() ? "" : ",") + e; if (e[0] == f.engine) ok = true; }
        if (!ok) Failed(r, Fail::Engine, "engine type " + std::string(1, f.engine ? f.engine : '?') + " filed, only " + list + " allowed.");
    }
    bool even = EvenLevel(f.rflFt);
    if (c.direction == "EVEN" || c.direction == "ODD") {
        if (even != (c.direction == "EVEN"))
            Failed(r, Fail::Direction, FlStr(f.rflFt) + " is " + (even ? "even" : "odd") + ", this route needs an " + Lower(c.direction) + " level.");
        else r.notes.push_back(Lower(c.direction));
    } else if (c.direction != "ANY") {
        Failed(r, Fail::Direction, "the rule's direction " + c.direction + " is not EVEN, ODD or ANY: tell the vACC.");
    }
    if (c.minFl > 0 && fl < c.minFl) Failed(r, Fail::Min, FlStr(f.rflFt) + " is below the minimum FL" + std::to_string(c.minFl) + ".");
    if (c.maxFl > 0 && fl > c.maxFl) Failed(r, Fail::Max, FlStr(f.rflFt) + " is above the maximum FL" + std::to_string(c.maxFl) + ".");
    if (std::find(c.forbidden.begin(), c.forbidden.end(), fl) != c.forbidden.end())
        Failed(r, Fail::Forbidden, FlStr(f.rflFt) + " is not allowed on this route.");
    if (!c.navigation.empty() && (!f.capability || c.navigation.find(f.capability) == std::string::npos))
        Failed(r, Fail::Navigation, "equipment code " + std::string(1, f.capability ? f.capability : '?') + " filed, needs one of " + c.navigation + ".");
}

// The airway runs the rules under `keys` allow for a destination, each once, in Core's order
inline std::vector<std::vector<std::string>> PermittedRuns(const AirportRules& ar, const std::vector<std::string>& keys,
                                                           const std::string& dest) {
    std::vector<std::vector<std::string>> runs;
    for (const auto& key : keys) {
        auto it = ar.sids.find(key);
        if (it == ar.sids.end()) continue;
        for (const auto& c : it->second) {
            bool destOk = c.destinations.empty();
            for (const auto& d : c.destinations) if (dest.compare(0, d.size(), d) == 0) destOk = true;
            if (!destOk) continue;
            for (const auto& a : c.airways)
                if (!(a.size() == 1 && a[0] == "DCT") && std::find(runs.begin(), runs.end(), a) == runs.end()) runs.push_back(a);
        }
    }
    return runs;
}
inline std::string Joined(const std::vector<std::string>& v) {
    std::string s;
    for (const auto& t : v) s += (s.empty() ? "" : " ") + t;
    return s;
}
// Why no permitted route fits, as the UK's VFPC: where the filed route leaves the permitted route it follows
// furthest ("Expected PASIP after L200, found DAXEN"), then examples: that route and those from the same point
// first. `filed` is the route as checked (up to the FIR exit `checkedTo`, if any).
constexpr size_t kExamples = 3;
inline std::string RouteWhy(const std::vector<std::vector<std::string>>& runs, const std::vector<std::string>& filed,
                            const std::string& checkedTo) {
    const std::vector<std::string>* best = nullptr;
    size_t matched = 0, at = 0;
    for (const auto& run : runs)
        for (size_t i = 0; i < filed.size(); i++) {
            size_t k = 0;
            while (k < run.size() && i + k < filed.size() && filed[i + k] == run[k]) k++;
            if (k > matched && k < run.size()) { best = &run; matched = k; at = i + k; }
        }
    std::string s;
    if (best) {
        std::string found = at < filed.size() ? filed[at]
                          : checkedTo.empty() ? "the end of the route" : "nothing more before the FIR exit " + checkedTo;
        s = "Expected " + (*best)[matched] + " after " + (*best)[matched - 1] + ", found " + found + ".";
    } else {
        std::vector<std::string> start(filed.begin(), filed.begin() + (std::ptrdiff_t)std::min<size_t>(3, filed.size()));
        s = start.empty() ? "No route filed." : "Filed " + Joined(start) + (filed.size() > 3 ? " ..." : "") +
                                                ", which joins none of the permitted routes.";
    }
    // examples: the nearest route, the others sharing its start, then the rest
    std::vector<const std::vector<std::string>*> order;
    if (best) order.push_back(best);
    for (int pass = 0; pass < 2; pass++)
        for (const auto& run : runs) {
            if (&run == best) continue;
            bool same = best && run.front() == best->front();
            if (same == (pass == 0)) order.push_back(&run);
        }
    std::string ex;
    for (size_t i = 0; i < order.size() && i < kExamples; i++) ex += (i ? " / " : "") + Joined(*order[i]);
    if (order.size() > kExamples) ex += ", +" + std::to_string(order.size() - kExamples) + " more";
    return s + (ex.empty() ? "" : " Permitted: " + ex + ".");
}

// VFPC validizeSid, with two differences so that valid flight plans pass:
// - When the SID's first waypoint has no rules at the airport, or no SID is set yet (EuroScope only sets one once a
//   runway is active), the rules are found by the route: first the rules of a point on the filed route, then any
//   rule whose airways the route follows. This is how ORBB's rules, keyed on the aerodrome VOR (BGD, BSR, ...), are
//   found for a flight on NOLDO1A. A SID that has rules of its own is still only checked against those.
// - The direction above FL410 (EvenLevel).
inline Result Check(const Rules& rules, const Flight& f) {
    Result r;
    if (f.vfr) { r.checked = r.vfr = true; return r; }
    auto apt = rules.find(Upper(f.origin));
    if (apt == rules.end()) return r;                   // no rules for the airport: nothing to show
    r.checked = true;
    const AirportRules& ar = apt->second;
    auto fail = [&r](Fail x, const std::string& why) { Failed(r, x, why); return r; };

    // SESRU1A -> SESRU and 1A; a SID with no number is no SID, except VCT (vectors)
    std::string sid = Upper(Trim(f.sid)), point, suffix;
    size_t digit = sid.find_first_of("0123456789");
    point = sid.substr(0, digit);
    if (digit != std::string::npos) suffix = sid.substr(digit);
    r.noSid = point.empty() || (suffix.empty() && point != "VCT");

    std::string dest = Upper(f.destination), viaDest, viaAirway;
    // The route only up to the first FIR exit point: what comes after it is not the vACC's to check
    std::string exitPt = Upper(Trim(f.firExit));
    auto route = NormaliseRoute(f.route);
    // An exit point the airway passes without it being filed (NOLDO B411 SAV) is put in as if it were
    // (NOLDO B411 PAXAT B411 SAV), as controllers did by hand
    std::string impliedVia;
    std::string exitAwy = Upper(Trim(f.exitAirway));
    if (!exitPt.empty() && !exitAwy.empty() && std::find(route.begin(), route.end(), exitPt) == route.end()) {
        // shortcut: the airway's first filed use, a route that files it twice before the exit would need its segment
        auto awy = std::find(route.begin(), route.end(), exitAwy);
        if (awy != route.end() && awy != route.begin() && awy + 1 != route.end()) {
            route.insert(awy + 1, { exitPt, exitAwy });
            impliedVia = exitAwy;
        }
    }
    const auto whole = route;
    auto filed = whole;
    auto cut = exitPt.empty() ? filed.end() : std::find(filed.begin(), filed.end(), exitPt);
    // A permitted route must start by the exit point and may go on past it. Its airways come after the SID point, so
    // when the exit is the route's first point they may start just after it
    size_t maxStart = SIZE_MAX;
    if (cut != filed.end()) {
        size_t at = (size_t)(cut - filed.begin()), first = !filed.empty() && IsProcedureName(filed.front()) ? 1 : 0;
        maxStart = at <= first ? first + 1 : at;
        filed.erase(cut + 1, filed.end()); r.checkedTo = exitPt;
    }
    bool hasDct = false;
    for (const auto& raw : SplitWs(f.route)) {
        std::string t = Upper(raw);
        if (!impliedVia.empty() && t == impliedVia) break;   // the exit is on this airway
        if (t == "DCT") { hasDct = true; break; }
        if (!r.checkedTo.empty() && t.substr(0, t.find('/')) == r.checkedTo) break;
    }
    auto decide = [&](const std::string& key, const Condition& c) {
        r.sidPoint = key;
        if (!viaDest.empty()) r.notes.push_back("destination " + viaDest);
        if (!viaAirway.empty()) r.notes.push_back("via " + viaAirway);
        Apply(c, f, r);
        return r;
    };

    if (!r.noSid) {
        r.suffix = suffix;
        auto own = ar.sids.find(point);
        if (own != ar.sids.end()) {
            for (const auto& c : own->second)
                if (Fits(c, suffix, dest, whole, hasDct, viaDest, viaAirway, maxStart)) return decide(point, c);
            r.sidPoint = point;
            auto runs = PermittedRuns(ar, { point }, dest);
            return fail(Fail::Sid, runs.empty() ? "no rule for SID " + point + " covers destination " + dest + "."
                                                : "SID " + point + ": " + RouteWhy(runs, filed, r.checkedTo));
        }
    }

    // Found by the route: the rules of points on the filed route, in route order, then the others in Core's order,
    // where only a condition the route follows by airway counts (so a rule with no filters doesn't catch everything)
    r.byRoute = true;
    std::vector<const std::string*> onRoute;
    for (const auto& t : filed) {
        auto it = ar.sids.find(t);
        if (it != ar.sids.end() && std::find(onRoute.begin(), onRoute.end(), &it->first) == onRoute.end()) onRoute.push_back(&it->first);
    }
    std::string sfx = r.noSid ? std::string() : suffix;
    for (const std::string* key : onRoute)
        for (const auto& c : ar.sids.at(*key))
            if (Fits(c, sfx, dest, whole, hasDct, viaDest, viaAirway, maxStart)) return decide(*key, c);
    for (const auto& key : ar.order) {
        bool seen = false;
        for (const std::string* k : onRoute) if (*k == key) seen = true;
        if (seen) continue;
        for (const auto& c : ar.sids.at(key))
            if (!c.airways.empty() && Fits(c, sfx, dest, whole, hasDct, viaDest, viaAirway, maxStart)) return decide(key, c);
    }
    // Nothing fits: the route is wrong (RTE), not the SID. Many airports (all of ORBB's) have no SID rules at all.
    r.byRoute = false;
    if (!r.noSid) r.sidPoint = point;
    auto runs = PermittedRuns(ar, ar.order, dest);
    fail(Fail::Route, runs.empty() ? "no permitted route out of " + apt->first + " to " + dest + " in the rules."
                                   : RouteWhy(runs, filed, r.checkedTo));
    if (!r.noSid) r.notes.push_back("SID " + point + " has no rules of its own");
    return r;
}

// The last line of a failed result: the SRD entry has what the check leaves out (its notes, other options)
constexpr const char* kCheckSrd = "Check the SRD as well: KWIQ menu > SRD Search, with the aircraft selected.";
// Explain FPC result (VFPC checkFPDetail): a summary line, a line per failure ("RTE - Route: ..."), then the SRD
// reminder, separated by '\n' (each is its own line in the KWIQ FPC chat tab)
inline std::string Explain(const Result& r, const Flight& f) {
    std::string head = Upper(f.origin) + " -> " + Upper(f.destination) + " " + (f.rflFt > 0 ? FlStr(f.rflFt) : "FL---");
    if (r.vfr) return head + ": VFR, not checked.";
    if (!r.checked) return head + ": no flight plan check rules for " + Upper(f.origin) + ".";
    std::string sid = Upper(Trim(f.sid));
    std::string s = head + (r.noSid ? "" : " SID " + sid) + (r.Passed() ? ": passed" : ": failed");
    std::vector<std::string> notes;
    if (!r.checkedTo.empty()) notes.push_back("route checked up to FIR exit " + r.checkedTo);
    if (r.byRoute) notes.push_back(std::string(r.noSid ? "no SID set, " : "") + "rules for " + r.sidPoint + " by the route");
    notes.insert(notes.end(), r.notes.begin(), r.notes.end());
    for (size_t i = 0; i < notes.size(); i++) s += (i ? ", " : " (") + notes[i];
    s += notes.empty() ? "." : ").";
    for (size_t i = 0; i < r.fails.size(); i++)
        s += std::string("\n") + Code(r.fails[i]) + " - " + Title(r.fails[i]) + ": " + (i < r.reasons.size() ? r.reasons[i] : "");
    if (!r.fails.empty()) s += "\n" + std::string(kCheckSrd);
    return s;
}

} // namespace kwiq::fpc
