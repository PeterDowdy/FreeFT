// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

// Retail message gate for single-player status messages (catalogue §4 messages). Retail Fallout
// Tactics only prints strings from its locale tables (locale/game/reason.txt log_* / ent_*,
// combat.txt, misc.txt ...) and the mission's own text. FreeFT's game code still emits many
// invented toasts; here every message is either
//  - passed through when it already is a retail string (locale value with <user>/<thing>/...
//    placeholders as wildcards) or carries mission text,
//  - rewritten to the retail string with the same meaning (table below), or
//  - dropped.

#include "sys/retail_messages.h"

#include "sys/locale.h"

#include <regex>
#include <unordered_set>

namespace retail_messages {

namespace {

	// Locale value split at its <placeholders>: literal pieces, matched in order.
	struct RetailPattern {
		vector<string> lits;
		bool lead_wild = false, trail_wild = false;
	};

	string trimCopy(const string &s) {
		size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
		return a == string::npos ? string() : s.substr(a, b - a + 1);
	}

	bool globMatch(const RetailPattern &pat, const string &text) {
		const auto &lits = pat.lits;
		if(lits.empty())
			return false;
		size_t pos = 0, end = text.size();
		size_t first = 0, last = lits.size();
		if(!pat.lead_wild) {
			if(!text.starts_with(lits[0]))
				return false;
			pos = lits[0].size();
			first = 1;
		}
		if(!pat.trail_wild && last > first) {
			const string &tail = lits[last - 1];
			if(tail.size() > end - pos || !text.ends_with(tail))
				return false;
			end -= tail.size();
			last--;
		} else if(!pat.trail_wild && last == first && pos != end) {
			return false;
		}
		for(size_t i = first; i < last; i++) {
			size_t f = text.find(lits[i], pos);
			if(f == string::npos || f + lits[i].size() > end)
				return false;
			pos = f + lits[i].size();
		}
		return true;
	}

	struct RetailStringIndex {
		std::unordered_set<string> exact;
		vector<RetailPattern> patterns;

		RetailStringIndex() {
			for(const auto &[key, raw] : locale::allEntries()) {
				string value = trimCopy(raw);
				if(value.empty())
					continue;
				if(value.find('<') == string::npos) {
					exact.insert(value);
					continue;
				}
				RetailPattern pat;
				size_t lit_len = 0, i = 0;
				string cur;
				while(i < value.size()) {
					if(value[i] == '<') {
						size_t close = value.find('>', i);
						if(close == string::npos)
							break;
						if(cur.empty() && pat.lits.empty())
							pat.lead_wild = true;
						if(!cur.empty())
							pat.lits.push_back(cur), lit_len += cur.size();
						cur.clear();
						i = close + 1;
						pat.trail_wild = true;
						continue;
					}
					cur += value[i++];
					pat.trail_wild = false;
				}
				if(!cur.empty())
					pat.lits.push_back(cur), lit_len += cur.size();
				// Placeholder-only or near-empty strings would match anything
				if(lit_len >= 6)
					patterns.push_back(std::move(pat));
			}
		}

		bool matches(const string &text) const {
			if(exact.count(text))
				return true;
			for(const auto &pat : patterns)
				if(globMatch(pat, text))
					return true;
			return false;
		}
	};

	// FreeFT message -> retail string. user/thing/amount: regex group (>0), 0 = not used,
	// -1 = <user> is the active soldier.
	struct RetailRewrite {
		const char *regex, *key;
		int user, thing, amount;
		const char *thing_literal = nullptr;
	};

	const RetailRewrite s_rewrites[] = {
		{"^Not enough AP.*", "log_badAP", 0, 0, 0},
		{"^Magazine is already full\\.$", "log_weaponFull", 0, 0, 0},
		{"^(No spare ammunition|Out of ammo).*", "log_noAmmoLeft", 0, 0, 0},
		{"^Inventory full.*", "log_tooHeavy", 0, 0, 0},
		{"^(.+) entered Sneak mode$", "log_sneak", 1, 0, 0},
		{"^(.+) requires full action points for Overwatch$", "log_overwatchRequiresAP", 0, 0, 0},
		{"^(.+) Overwatch ON$", "log_overwatchEnabled", 0, 0, 0},
		{"^Caught stealing!.*", "log_stealCaught", -1, 0, 0},
		{"^Lockpick succeeded: (door|container) unlocked!$", "log_lockpickUnlocked", -1, 1, 0},
		{"^Failed to pick the (door|container) lock\\.$", "log_lockpickFail", -1, 1, 0},
		{"^Lockpicked (door) .*", "log_lockpickUnlocked", -1, 1, 0},
		{"^Unlocked (container) .*", "log_lockpickUnlocked", -1, 1, 0},
		{"^Failed to lockpick (door) .*", "log_lockpickFail", -1, 1, 0},
		{"^Failed to unlock (container) .*", "log_lockpickFail", -1, 1, 0},
		{"^Target is already at full health\\.$", "ent_healDoesntNeed", 0, 0, 0},
		{"^Target does not require medical treatment\\.$", "ent_healDoesntNeed", 0, 0, 0},
		{"^Target is fully Bandaged\\.$", "ent_healBandages", 0, 0, 0},
		{"^Requires a First Aid item\\.$", "log_healRequiresFirstAid", -1, 0, 0},
		{"^Requires a Doctor item\\.$", "log_healRequiresDoctor", -1, 0, 0},
		{"^(First Aid|Doctor) succeeded: healed \\+(\\d+) HP\\.$", "ent_heal", 0, 0, 2},
		{"^Doctor succeeded: crippled limbs treated\\.$", "ent_healAllCripples", 0, 0, 0},
		{"^(First Aid failed to heal the target|Doctor treatment failed)\\.$", "ent_healFail", 0, 0, 0},
		{"^(First Aid|Doctor) must be used on a living character\\.$", "log_invalidTarget", 0, 0, 0},
		{"^Lockpick requires a locked door or container\\.$", "log_invalidTarget", 0, 0, 0},
		{"^(Science check failed\\.|Failed to (hack terminal|disable barrier).*)$", "log_failedScience",
		 0, 0, 0},
		{"^Hacked terminal.*", "log_usedScience", 0, 0, 0},
		{"^Repair check: target requires no mechanical repair\\.$", "ent_repairDoesntNeed", 0, 0, 0},
		{"^Repair failed\\.$", "log_repairFail", -1, 0, 0},
		{"^Cannot use weapon in current stance\\.$", "CombatFailBadSequence", 0, 0, 0},
		{"^Target is too close\\.$", "CombatFailTooClose", 0, 0, 0},
		{"^Disarmed the (.+?)[.!].*$", "log_trapDisarm", -1, 1, 0},
		{"^Failed to disarm the (.+)\\.$", "log_trapFailDisarm", -1, 1, 0},
		{"^Boggled by the complexity of the (.+)\\.$", "log_trapFailWarning", -1, 1, 0},
		{"^Fumbled carelessly and set off the (.+)!$", "log_trapCriticalFail", -1, 1, 0},
		{"^(.+) succumbed to poison!$", "log_poisonDeath", 1, 0, 0},
		{"^(.+) died from lethal radiation poisoning!$", "log_radiationDeath", 1, 0, 0},
		{"^(.+) has died\\.$", "log_genericHealDeath", 1, 0, 0},
		{"^(.+) is addicted to (.+)!$", "log_addicted", 1, 2, 0},
		{"^(.+) used up\\.$", "log_itemUsedUp", 0, 1, 0},
		{"^\\+(\\d+) XP \\(.*\\)$", "log_gainExperience", 0, 0, 1},
		{"^No saved campaign found.*", "mission_noQuickSave", 0, 0, 0},
		{"^Cannot use (.+) right now\\.$", "log_itemNotAllowed", 0, 0, 0},
	};

	void replaceAll(string &s, const string &from, const string &to) {
		for(size_t p = s.find(from); p != string::npos; p = s.find(from, p + to.size()))
			s.replace(p, from.size(), to);
	}

} // namespace

string toRetail(const string &raw, const std::map<string, string> &mission_strings,
			   const string &active_name) {
	static const RetailStringIndex s_index;
	static const vector<std::regex> s_regexes = [] {
		vector<std::regex> out;
		for(const auto &rw : s_rewrites)
			out.emplace_back(rw.regex);
		return out;
	}();

	string text = trimCopy(raw);
	if(text.empty())
		return {};
	// Trigger-driven mission text (objectives, radio / speech nodes) is the mission's own text
	if(text.starts_with("New Objective: ") || text.starts_with("Objective Complete: ") ||
	   text.starts_with("[Radio] "))
		return text;
	if(s_index.matches(text))
		return text;
	for(const auto &[key, value] : mission_strings)
		if(value.size() >= 16 && text.find(trimCopy(value)) != string::npos)
			return text;

	for(size_t i = 0; i < s_regexes.size(); i++) {
		std::smatch m;
		if(!std::regex_match(text, m, s_regexes[i]))
			continue;
		const auto &rw = s_rewrites[i];
		string out = trimCopy(locale::get(rw.key, ""));
		if(out.empty())
			return {};
		string user;
		if(rw.user > 0)
			user = m[rw.user].str();
		else if(rw.user < 0)
			user = active_name;
		replaceAll(out, "<user>", user);
		if(rw.thing > 0)
			replaceAll(out, "<thing>", m[rw.thing].str());
		if(rw.amount > 0)
			replaceAll(out, "<amount>", m[rw.amount].str());
		if(out.find('<') != string::npos)
			return {}; // a placeholder FreeFT cannot fill
		return out;
	}
	return {};
}

}
