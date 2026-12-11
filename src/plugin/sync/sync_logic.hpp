// sync_logic.hpp - ".kwiq sync" (#115): send the controller's own view of the lists to every other scope again, so
// a controller who joined late or missed an update sees the clearance received flags, ground status, requests,
// temporary altitudes, speeds and the rest.
// How (after vSID's ".vsid sync", https://github.com/Gameagle/vSID, syncManager.cpp; GPL-3.0):
//   * Clearance flag and ground status: EuroScope shares them as scratchpad words (CLEA, STUP, PUSH, TAXI, DEPA)
//     that every scope applies itself. The plugin writes the word, waits until EuroScope reports it, then puts the
//     scratchpad back as it was.
//   * Requests (VCH's lists, kept on each scope only): ".KWIQ_REQ_<type><time>" the same way; another KWIQ adds it
//     to its own list, never sends it on.
//   * Temporary altitude, speed, Mach, rate, heading, direct-to and strip annotations: set again to the value they
//     have, with EuroScope's own setters. If EuroScope doesn't send a value that didn't change, nothing happens.
// Safe by design: only what the controller is responsible for (an aircraft nobody else tracks: its departure
// items at an airfield where the user provides Delivery, Ground or Tower, the rest when the user tracks it), never
// an empty value, a clearance flag only when it is set (so it never clears anyone's), a scratchpad someone types
// into meanwhile is left alone, and every scratchpad is put back.
// Pure logic (no Windows / EuroScope dependencies), unit-tested in test/test_logic.cpp.
// License: GPL-3.0-or-later
#pragma once

#include "kwiq_logic.hpp"
#include <array>
#include <ctime>
#include <deque>
#include <map>

namespace kwiq::sync {

constexpr const char* kClearance = "CLEA";
constexpr const char* kRequestPrefix = ".KWIQ_REQ_";
constexpr int kAnnotations = 9;                       // EuroScope's flight strip annotations 0..8
constexpr int kVchRequestAnnotation = 2;              // VCH's, unused (its requests are kept in the plugin)
constexpr std::time_t kEchoSeconds = 3;               // waiting for EuroScope to report a scratchpad write
constexpr std::time_t kCooldownSeconds = 30;          // between two syncs
// Sync only sends: right after logon EuroScope is still receiving everyone's data, so what it holds may be
// older than theirs (a ground status sent then could set someone else's back)
constexpr std::time_t kLogonWaitSeconds = 120;
constexpr size_t kParallel = 10;                      // aircraft whose scratchpad is written at a time
constexpr std::time_t kRequestMaxAge = 3600;          // a synced request older than this is ignored

// EuroScope's ground status words, in their order on the ground
inline int GroundStage(const std::string& s) {
    if (s == "STUP") return 1;
    if (s == "PUSH") return 2;
    if (s == "TAXI") return 3;
    if (s == "DEPA") return 4;
    return 0;
}
// VCH's request types (C clearance, S start-up, P push, T taxi, D departure) and the ground status that answers it
inline int RequestStage(char type) {
    switch (type) {
    case 'C': return 0;
    case 'S': return 1;
    case 'P': return 2;
    case 'T': return 3;
    case 'D': return 4;
    }
    return -1;
}

// A scratchpad that is one of the sync's own words or another plugin's message: never put back, so a stale one
// isn't sent to every scope again (vSID does the same)
inline bool IsSyncWord(const std::string& scratch) {
    std::string s = Upper(Trim(scratch));
    return s == kClearance || GroundStage(s) > 0 || s.rfind(".KWIQ_", 0) == 0 || s.rfind(".VSID", 0) == 0;
}

// ---- what to send for one aircraft ------------------------------------------------------------------------
struct Facts {
    std::string callsign, groundState, scratch, request;   // request: VCH's, e.g. "T1765000000" (type, then time)
    bool clearance = false, tracked = false, trackedByMe = false;
    bool departureMine = false;                         // the user provides Delivery, Ground or Tower at the origin
    bool arrivalMine = false;                           // ... Tower at the destination
    int clearedAlt = 0, speed = 0, mach = 0, rate = 0, heading = 0;
    std::string directTo;
    std::array<std::string, kAnnotations> annotations;
};
struct Plan {
    std::vector<std::string> words;                     // scratchpad words, in order
    bool assigned = false;                              // set temp alt, speed, Mach, rate, heading, direct-to again
    std::vector<int> annotations;                       // strip annotations to set again
    bool Empty() const { return words.empty() && !assigned && annotations.empty(); }
};
constexpr int kAnnotationHoldShort = 4, kAnnotationClearedToLand = 3;   // VCH's (Constant.hpp)

inline Plan Decide(const Facts& f) {
    Plan p;
    if (f.callsign.empty() || (f.tracked && !f.trackedByMe)) return p;     // someone else's to send
    if (f.departureMine) {
        if (f.clearance) p.words.push_back(kClearance);
        if (GroundStage(f.groundState) > 0) p.words.push_back(f.groundState);
        if (f.request.size() > 1 && RequestStage(f.request[0]) >= 0 && AllDigits(f.request, 1, f.request.size() - 1))
            p.words.push_back(kRequestPrefix + f.request);
    }
    if (f.trackedByMe)
        p.assigned = f.clearedAlt > 0 || f.speed > 0 || f.mach > 0 || f.rate != 0 || f.heading > 0 || !Trim(f.directTo).empty();
    for (int i = 0; i < kAnnotations; i++) {
        if (i == kVchRequestAnnotation || Trim(f.annotations[i]).empty()) continue;
        bool mine = f.trackedByMe || (i == kAnnotationHoldShort && f.departureMine) ||
                    (i == kAnnotationClearedToLand && f.arrivalMine);
        if (mine) p.annotations.push_back(i);
    }
    return p;
}

// ---- a request another scope sent ---------------------------------------------------------------------------
struct Request { char type = 0; std::time_t time = 0; };
// ".KWIQ_REQ_T1765000000" -> T, 1765000000; anything else -> type 0
inline Request ParseRequest(const std::string& scratch) {
    std::string s = Upper(Trim(scratch));
    std::string pre = kRequestPrefix;
    Request r;
    if (s.size() < pre.size() + 2 || s.compare(0, pre.size(), pre) != 0) return r;
    char type = s[pre.size()];
    if (RequestStage(type) < 0 || !AllDigits(s, pre.size() + 1, s.size() - pre.size() - 1) || s.size() - pre.size() - 1 > 12) return r;
    r.type = type;
    r.time = (std::time_t)std::stoll(s.substr(pre.size() + 1));
    return r;
}
// Take it into the local list? Not if it is too old or from the future, if the aircraft is already past it on
// the ground, or if the local list has a newer request for the aircraft (localTime 0: none)
inline bool TakeRequest(const Request& r, std::time_t now, const std::string& groundState, std::time_t localTime) {
    if (!r.type || r.time > now + 60 || now - r.time > kRequestMaxAge) return false;
    if (GroundStage(groundState) > 0 && GroundStage(groundState) >= RequestStage(r.type)) return false;   // any status is past C
    return localTime == 0 || localTime < r.time;
}

// ---- the scratchpad writes, one aircraft at a time each, kParallel aircraft at once ----------------------------
// Each aircraft: write its words one by one, each once EuroScope has reported the one before (or after
// kEchoSeconds), then put back what the scratchpad had. If something else appears in the scratchpad meanwhile
// (a controller typed), the rest is dropped and the scratchpad is left as it is.
class Writer {
public:
    struct Write { std::string callsign, text; };

    // Queue an aircraft's words; false if it is queued already (one sync at a time)
    bool Add(const std::string& callsign, const std::vector<std::string>& words, const std::string& scratch) {
        if (words.empty() || jobs_.count(callsign)) return false;
        Job j;
        j.words.assign(words.begin(), words.end());
        j.restore = IsSyncWord(scratch) ? "" : scratch;
        jobs_[callsign] = std::move(j);
        order_.push_back(callsign);
        return true;
    }
    // EuroScope reported the aircraft's scratchpad. Our word: the next one can go. Text of someone's own (not
    // empty, not a sync word, not what is put back at the end): they typed, so the rest is dropped and their text
    // stays. Empty: EuroScope may clear a word it applied, so that is no reason to stop.
    void Seen(const std::string& callsign, const std::string& scratch) {
        auto it = jobs_.find(callsign);
        if (it == jobs_.end()) return;
        Job& j = it->second;
        std::string s = Upper(Trim(scratch));
        if (!j.waiting.empty() && s == Upper(j.waiting)) { j.waiting.clear(); return; }
        if (s.empty() || IsSyncWord(s) || s == Upper(Trim(j.restore))) return;
        aborted_++;
        Drop(callsign);
    }
    // The clearance flag or ground status changed: EuroScope doesn't always report those words as a scratchpad
    void SeenState(const std::string& callsign, bool groundState) {
        auto it = jobs_.find(callsign);
        if (it == jobs_.end()) return;
        const std::string& w = it->second.waiting;
        if ((groundState && GroundStage(w) > 0) || (!groundState && w == kClearance)) it->second.waiting.clear();
    }
    // A word that no longer holds when its turn comes (the aircraft moved on, the flag was taken off): not
    // written, so a stale one never goes out
    void Skip(const std::string& callsign) {
        auto it = jobs_.find(callsign);
        if (it == jobs_.end() || it->second.waiting.empty()) return;
        it->second.waiting.clear();
        written_--;
        skipped_++;
    }
    // The writes to make now; `gone` says whether an aircraft is gone (then it is dropped)
    template <class Gone>
    std::vector<Write> Step(std::time_t now, Gone gone) {
        std::vector<Write> out;
        size_t active = 0;
        for (size_t i = 0; i < order_.size() && active < kParallel;) {
            const std::string cs = order_[i];
            Job& j = jobs_[cs];
            if (gone(cs)) { Drop(cs); continue; }
            active++;
            if (!j.waiting.empty() && now - j.sentAt < kEchoSeconds) { i++; continue; }
            if (!j.waiting.empty()) timeouts_++;
            if (!j.words.empty()) {
                j.waiting = j.words.front();
                j.words.pop_front();
                j.sentAt = now;
                out.push_back({ cs, j.waiting });
                written_++;
                i++;
                continue;
            }
            out.push_back({ cs, j.restore });           // done: as it was
            Drop(cs);
        }
        return out;
    }
    // Stop: the scratchpads to put back now
    std::vector<Write> Stop() {
        std::vector<Write> out;
        for (const auto& cs : order_) out.push_back({ cs, jobs_[cs].restore });
        jobs_.clear();
        order_.clear();
        return out;
    }
    bool Busy() const { return !jobs_.empty(); }
    bool Writing(const std::string& callsign) const { return jobs_.count(callsign) > 0; }
    size_t Written() const { return written_; }
    size_t Timeouts() const { return timeouts_; }
    size_t Aborted() const { return aborted_; }
    size_t Skipped() const { return skipped_; }
    void ResetCounts() { written_ = timeouts_ = aborted_ = skipped_ = 0; }

private:
    struct Job {
        std::deque<std::string> words;
        std::string restore, waiting;
        std::time_t sentAt = 0;
    };
    void Drop(const std::string& cs) {
        jobs_.erase(cs);
        order_.erase(std::remove(order_.begin(), order_.end(), cs), order_.end());
    }
    std::map<std::string, Job> jobs_;
    std::vector<std::string> order_;
    size_t written_ = 0, timeouts_ = 0, aborted_ = 0, skipped_ = 0;
};

} // namespace kwiq::sync
