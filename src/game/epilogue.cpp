// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "game/epilogue.h"

#include <cctype>

namespace game {

namespace {

string toLowerAscii(const string &s) {
	string out = s;
	for(char &c : out)
		c = (char)std::tolower((unsigned char)c);
	return out;
}

bool hasCompleted(const std::set<string> &completed_missions, const char *mission_stem,
				  const char *alt_name = nullptr) {
	string stem_low = toLowerAscii(mission_stem);
	string xml_low = stem_low + ".xml";
	string alt_low = alt_name ? toLowerAscii(alt_name) : string();
	for(const auto &m : completed_missions) {
		string lm = toLowerAscii(m);
		if(lm == stem_low || lm == xml_low || (!alt_low.empty() && lm == alt_low))
			return true;
	}
	return false;
}

int getGlobalVar(const std::map<string, int> &global_vars, const char *key, int fallback = 0) {
	auto it = global_vars.find(key);
	if(it != global_vars.end())
		return it->second;
	return fallback;
}

string karmaTitle(int karma) {
	if(karma >= 60)
		return "Paragon of the Wastes";
	if(karma >= 15)
		return "Guardian of Order";
	if(karma <= -60)
		return "Scourge of the Midwest";
	if(karma <= -15)
		return "Ruthless Enforcer";
	return "Pragmatic Soldier";
}

} // namespace

bool canChooseBarnakyEnding(int /*karma*/, bool has_marias_locket, bool barnaky_flag) {
	// Retail Vault 0 rule: General Barnaky's brain cannot be persuaded to merge cleanly
	// without Maria's Locket in inventory or the Barnaky locket quest flag set.
	return has_marias_locket || barnaky_flag;
}

vector<EpilogueSlide> generateFullEpilogue(int ending_idx, int karma, const string &rank,
										   const std::set<string> &completed_missions,
										   const std::map<string, int> &global_vars) {
	vector<EpilogueSlide> slides;
	const bool good = (karma >= 0);
	const string k_tier = karmaTitle(karma);
	const string rank_label = rank.empty() ? string("Initiate") : rank;
	const int completed_count = (int)completed_missions.size();

	// ======================== OPENING / VAULT 0 FINALE SLIDES ========================
	if(ending_idx == 2) {
		// Ending 2: General Barnaky merges with the Calculator
		slides.push_back(
			{"Vault 0 — General Barnaky's Ascension",
			 "Moved by the memory of Maria's locket, General Simon Barnaky's preserved mind merges "
			 "with the Calculator inside Cheyenne Mountain. His fierce devotion to the Brotherhood "
			 "restores discipline to the robotic legions, ending the Calculator's blind slaughter.",
			 "End_c.bik"});
		slides.push_back(
			{"The Midwestern Brotherhood Under Barnaky",
			 "With Barnaky guiding the cybernetic network and your leadership as " + rank_label +
				 " (" + k_tier + ", " + std::to_string(completed_count) +
				 " operations completed), human settlements thrive under iron-clad Brotherhood "
				 "protection—yet Barnaky's old prejudice drives mutants and ghouls to the fringes.",
			 "End_c.bik"});
	} else if(ending_idx == 1) {
		// Ending 1: Player merges with the Calculator (Good vs Evil)
		if(good) {
			slides.push_back(
				{"Vault 0 — A Benevolent Synthesis",
				 "You step into the neural chamber and merge your consciousness with the "
				 "Calculator. Tempered by compassion and discipline, the machine's madness is "
				 "purged and Vault 0's vast factories turn toward healing the Midwest.",
				 "End_b.bik"});
			slides.push_back(
				{"Dawn of a New Midwest",
				 "Remembered as " + rank_label + " and " + k_tier + " across " +
					 std::to_string(completed_count) +
					 " completed operations, your synthesis unites humans, ghouls, and super "
					 "mutants under a prosperous Brotherhood renaissance.",
				 "End_b.bik"});
		} else {
			slides.push_back(
				{"Vault 0 — The Steel Sovereign",
				 "You claim the Calculator's neural throne for yourself. Ruthless ambition "
				 "overwrites the machine's fractured directives, forging an unstoppable cybernetic "
				 "empire beneath Cheyenne Mountain.",
				 "End_d.bik"});
			slides.push_back(
				{"Dominion of Iron",
				 "Feared as " + rank_label + " and " + k_tier + " after " +
					 std::to_string(completed_count) +
					 " brutal campaigns, you bend the Midwestern Brotherhood and every frontier "
					 "town to your will. Order is absolute, paid for in blood.",
				 "End_d.bik"});
		}
	} else {
		// Ending 0: Destroy the Calculator
		slides.push_back(
			{"Vault 0 — The Calculator Destroyed",
			 "You shatter the Calculator's core and bring the rogue AI's crusade to a fiery end. "
			 "Across Colorado and Kansas, the robot legions freeze mid-stride and fall silent "
			 "forever.",
			 "End_a.bik"});
		slides.push_back(
			{"The Hard Road Ahead",
			 "Celebrated as " + rank_label + " (" + k_tier + ", " +
				 std::to_string(completed_count) +
				 " missions completed), you return to a Brotherhood without Vault 0's automated "
				 "forges—forcing the Midwest to rebuild the slow, human way.",
			 "End_a.bik"});
	}

	// ======================== PER-TOWN FATE SLIDES (18 LOCATIONS) ========================

	// 1. Brahmin Wood (mission01)
	{
		bool done = hasCompleted(completed_missions, "mission01", "brahmin wood");
		bool elders_ok = getGlobalVar(global_vars, "brahmin_wood_saved", done ? 1 : 0) > 0;
		string body;
		if(done && good && elders_ok) {
			body = "Freed from raider predation and protected by Bunker Alpha patrols, Brahmin "
				   "Wood's tribals expand their herds and send generations of loyal initiates "
				   "into the Brotherhood's ranks.";
		} else if(done) {
			body = "Brahmin Wood survives the raider crisis, though harsh Brotherhood levies leave "
				   "the village wary of the steel-clad protectors on their doorstep.";
		} else {
			body = "Without decisive Brotherhood intervention, Brahmin Wood dwindles under "
				   "relentless raider extortion along the Illinois frontier.";
		}
		slides.push_back({"Brahmin Wood", body, "ss00.bik"});
	}

	// 2. Freeport (mission02)
	{
		bool done = hasCompleted(completed_missions, "mission02", "freeport");
		string body;
		if(done && good) {
			body = "With the raider syndicate routed from Freeport's ruins, the townsfolk rebuild "
				   "their barricades and turn the old crossroads into a thriving trade depot for "
				   "northern Illinois.";
		} else if(done) {
			body = "Freeport is cleared of raiders, but martial law and forced conscription leave "
				   "the settlement sullen and impoverished.";
		} else {
			body = "Freeport remains a lawless raider stronghold, choking off northern caravan "
				   "routes out of Chicago.";
		}
		slides.push_back({"Freeport", body, "ss00.bik"});
	}

	// 3. Rock Falls (mission03)
	{
		bool done = hasCompleted(completed_missions, "mission03", "rock falls");
		string body;
		if(done && good) {
			body = "The fall of the Rock Falls raider citadel shatters organized banditry in "
				   "northern Illinois. Freed captives return home, spreading word of Brotherhood "
				   "justice.";
		} else if(done) {
			body = "Rock Falls lies in smoldering ruin after your assault. No raider gang dares "
				   "return, though nearby settlers whisper darkly of the Brotherhood's wrath.";
		} else {
			body = "The raider fortress at Rock Falls continues to terrorize Illinois river "
				   "settlements for years to come.";
		}
		slides.push_back({"Rock Falls", body, "ss01.bik"});
	}

	// 4. Macomb (mission04)
	{
		bool done = hasCompleted(completed_missions, "mission04", "macomb");
		string body;
		if(done && good) {
			body = "Thanks to your rescue of the supply convoy in Macomb, Bunker Beta's logistics "
				   "hold firm and local farmers reopen the central Illinois trade roads.";
		} else if(done) {
			body = "Macomb's highway is secured by force, becoming a heavily taxed Brotherhood "
				   "checkpoint where few civilians linger.";
		} else {
			body = "Macomb's ruined streets remain a death trap of ambushes, severing direct "
				   "convoys between Bunkers Alpha and Beta.";
		}
		slides.push_back({"Macomb", body, "ss01.bik"});
	}

	// 5. Peoria (mission05)
	{
		bool done = hasCompleted(completed_missions, "mission05", "peoria");
		string body;
		if(done && good) {
			body = "Peoria's pre-war fusion core powers Bunker Beta and lights the surrounding "
				   "river town. Grateful mechanics form a guild allied with Brotherhood scribes.";
		} else if(done) {
			body = "Peoria is stripped of every working battery and generator for the war effort, "
				   "leaving the hollowed-out town in darkness.";
		} else {
			body = "Peoria's decaying industrial yards stay infested with scavengers and feral "
				   "packs, its pre-war power tech lost to rust.";
		}
		slides.push_back({"Peoria", body, "ss01.bik"});
	}

	// 6. Quincy (mission06)
	{
		bool done = hasCompleted(completed_missions, "mission06", "quincy");
		bool ghouls_saved = getGlobalVar(global_vars, "quincy_ghouls_saved", (done && good) ? 1 : 0) > 0;
		string body;
		if(done && ghouls_saved && ending_idx != 2) {
			body = "Saved from the Beastlord siege, Quincy becomes a rare model of human-ghoul "
				   "cooperation on the Mississippi, supplying medics and scouts to the Brotherhood.";
		} else if(done && ending_idx == 2) {
			body = "Quincy's human quarter flourishes under Barnaky's robot patrols, while the "
				   "town's surviving ghouls quietly pack up and drift southward.";
		} else if(done) {
			body = "Quincy survives the Beastlord attack, though heavy casualties and bitter "
				   "resentment scar the riverfront community.";
		} else {
			body = "Overrun by Beastlords, Quincy's riverside tenements fall silent beneath the "
				   "howl of mutated packs.";
		}
		slides.push_back({"Quincy", body, "ss02.bik"});
	}

	// 7. Mardin (mission07)
	{
		bool done = hasCompleted(completed_missions, "mission07", "mardin");
		string body;
		if(done && good) {
			body = "With the Beastlord hive at Mardin broken and its enslaved Deathclaws freed, "
				   "the intelligent pack remembers your mercy and guards the southern hills.";
		} else if(done) {
			body = "Mardin's caverns are purged of Beastlords, leaving only scorched rock and "
				   "warning beacons along the Missouri approach.";
		} else {
			body = "The Beastlord enclave in Mardin expands unchecked, threatening caravans "
				   "crossing the Mississippi River.";
		}
		slides.push_back({"Mardin", body, "ss02.bik"});
	}

	// 8. St. Louis (mission08)
	{
		bool done = hasCompleted(completed_missions, "mission08", "st. louis");
		string body;
		if(done && good) {
			body = "Breaking the Super Mutant blockade at St. Louis opens the Gateway to the West. "
				   "Bunker Gamma secures the river crossings and welcomes refugee settlers.";
		} else if(done) {
			body = "St. Louis is reduced to a fortified Brotherhood staging yard; beneath the "
				   "rusted Arch, only military convoys are permitted to cross.";
		} else {
			body = "St. Louis remains a contested warzone between Super Mutant remnants and "
				   "desperate river scavengers.";
		}
		slides.push_back({"St. Louis", body, "ss02.bik"});
	}

	// 9. Jefferson (mission09)
	{
		bool done = hasCompleted(completed_missions, "mission09", "jefferson");
		string body;
		if(done && good) {
			body = "With the Super Mutant power generators crippled in Jefferson, Missouri towns "
				   "reclaim the valley and restore riverboat trade along the Missouri River.";
		} else if(done) {
			body = "Jefferson's industrial ruins stand empty after your raid, patrolled only by "
				   "grim Brotherhood sweep teams.";
		} else {
			body = "Super Mutant outposts in Jefferson continue to raid central Missouri "
				   "settlements unabated.";
		}
		slides.push_back({"Jefferson", body, "ss03.bik"});
	}

	// 10. Kansas City (mission10)
	{
		bool done = hasCompleted(completed_missions, "mission10", "kansas city");
		bool nuke_saved = getGlobalVar(global_vars, "kansas_city_nuke", done ? 1 : 0) >= 0;
		string body;
		if(done && good && nuke_saved && ending_idx != 2) {
			body = "By defending Kansas City's ghoul enclave and securing the pre-war warhead, "
				   "you earn the undying gratitude of the ghouls—turning the ruins into a vital "
				   "Brotherhood ally.";
		} else if(done && ending_idx == 2) {
			body = "Barnaky's directive walls off Kansas City's ghoul quarter; though spared from "
				   "destruction, the enclave is permanently isolated from Brotherhood trade.";
		} else if(done) {
			body = "Kansas City's warhead is seized for the Brotherhood arsenal, leaving the "
				   "shattered ghoul community to fend for itself.";
		} else {
			body = "Kansas City remains a radioactive battleground locked in endless skirmishes "
				   "between Super Mutants and ghoul defenders.";
		}
		slides.push_back({"Kansas City", body, "ss03.bik"});
	}

	// 11. Osceola (mission11)
	{
		bool done = hasCompleted(completed_missions, "mission11", "osceola");
		string body;
		if(done && good && ending_idx != 2) {
			body = "Following the defeat of Gammorin's Warlord faction at Osceola, disillusioned "
				   "Super Mutants lay down their arms and seek peaceful integration with the "
				   "Brotherhood.";
		} else if(done) {
			body = "Osceola marks the graveyard of the Midwestern Super Mutant army. Its shattered "
				   "remnants scatter across the Ozarks, hunted to extinction.";
		} else {
			body = "Gammorin's mutant legions regroup around Osceola, posing a lingering threat "
				   "to southern Missouri.";
		}
		slides.push_back({"Osceola", body, "ss03.bik"});
	}

	// 12. Junction City (mission12)
	{
		bool done = hasCompleted(completed_missions, "mission12", "junction city");
		string body;
		if(done && good) {
			body = "Negotiating peace in Junction City secures the robot telemetry without "
				   "senseless bloodshed. Mayor Avellone's town grows into a proud Kansas trade hub.";
		} else if(done) {
			body = "Junction City surrenders its salvaged robot components at gunpoint, nursing "
				   "deep resentment toward every Brotherhood patrol that passes through.";
		} else {
			body = "Cut off from Brotherhood aid, Junction City struggles alone against raiding "
				   "Reavers and stray robot patrols.";
		}
		slides.push_back({"Junction City", body, "ss04.bik"});
	}

	// 13. Coldwater (mission16)
	{
		bool done = hasCompleted(completed_missions, "mission16", "coldwater");
		string body;
		if(done && good) {
			body = "Recovering the stolen power armour in Coldwater without leveling the town "
				   "wins lasting respect. Local artisans later help maintain Bunker Delta's gear.";
		} else if(done) {
			body = "Coldwater is made an example of what happens to those who hoard Brotherhood "
				   "technology. Few dare speak of the raid.";
		} else {
			body = "Coldwater's smugglers continue trafficking black-market Brotherhood gear "
				   "across southern Kansas.";
		}
		slides.push_back({"Coldwater", body, "ss04.bik"});
	}

	// 14. Newton (mission17)
	{
		bool done = hasCompleted(completed_missions, "mission17", "newton");
		bool elders_ok = getGlobalVar(global_vars, "newton_elders_saved", (done && good) ? 1 : 0) > 0;
		string body;
		if(done && elders_ok) {
			body = "Rescuing the Reaver elders from the robot onslaught in Newton persuades the "
				   "surviving Reaver Movement to fold its technical knowledge into the Brotherhood.";
		} else if(done) {
			body = "Newton falls quiet after the robot purge; the broken Reaver cult scatters "
				   "into the Kansas dust, its shrines abandoned.";
		} else {
			body = "Newton's Reaver sanctuary is wiped from the map by the Calculator's advancing "
				   "pacification columns.";
		}
		slides.push_back({"Newton", body, "ss04.bik"});
	}

	// 15. Canyon City (mission19)
	{
		bool done = hasCompleted(completed_missions, "mission19", "canyon city");
		string body;
		if(done && (ending_idx == 1 && good)) {
			body = "With the Calculator's factories reclaimed under your benevolent guidance, "
				   "Canyon City's automated repair yards are retooled to build agricultural "
				   "machinery and medical drones for Colorado.";
		} else if(done) {
			body = "The destruction of the Behemoth assembly bays in Canyon City broke the spine "
				   "of the robot offensive, leaving a monumental graveyard of silent steel.";
		} else {
			body = "Canyon City's ruined foundries remain hazardous traps of dormant turrets "
				   "and leaking coolant.";
		}
		slides.push_back({"Canyon City", body, "ss05.bik"});
	}

	// 16. Buena Vista (mission21)
	{
		bool done = hasCompleted(completed_missions, "mission21", "buena vista");
		string body;
		if(done && good) {
			body = "Shutting down the Calculator's regional power station in Buena Vista saved "
				   "countless frontier towns from pacification sweeps. Engineers later restore "
				   "clean hydroelectric power to the valley.";
		} else if(done) {
			body = "Buena Vista's shattered power grid stands as a grim monument to the final "
				   "push toward Cheyenne Mountain.";
		} else {
			body = "Buena Vista's high-voltage perimeter continues to crackle across the mountain "
				   "pass long after the war.";
		}
		slides.push_back({"Buena Vista", body, "ss05.bik"});
	}

	// 17. Scott City (mission22)
	{
		bool done = hasCompleted(completed_missions, "mission22", "scott city");
		bool prisoners_ok =
			getGlobalVar(global_vars, "scott_city_prisoners", (done && good) ? 1 : 0) > 0;
		string body;
		if(done && prisoners_ok) {
			body = "Liberating the human prisoners from Scott City's brain-extraction pens ends "
				   "the Calculator's darkest atrocity. Survivors rebuild the plains town as a "
				   "beacon of resilience.";
		} else if(done) {
			body = "Scott City's detention blocks are silenced forever, though the horrors "
				   "uncovered there haunt Brotherhood veterans for decades.";
		} else {
			body = "The grim camps of Scott City fall derelict, avoided by every caravan crossing "
				   "western Kansas.";
		}
		slides.push_back({"Scott City", body, "ss05.bik"});
	}

	// 18. Vault 0 (mission24 / mission25 / mission26)
	{
		bool entered_vault = hasCompleted(completed_missions, "mission24", "vault 0") ||
							 hasCompleted(completed_missions, "mission25") ||
							 hasCompleted(completed_missions, "mission26");
		string body;
		if(ending_idx == 2) {
			body = "Beneath Cheyenne Mountain, Vault 0 hums with renewed purpose under General "
				   "Barnaky's vigilant mind. Its preserved pre-war archives become the crown "
				   "jewel of the Midwestern Brotherhood.";
		} else if(ending_idx == 1 && good) {
			body = "Vault 0 transforms from a tomb of frozen elites into the beating heart of a "
				   "reborn Midwest—dispensing clean water, medicine, and pre-war knowledge to "
				   "every corner of the wasteland.";
		} else if(ending_idx == 1) {
			body = "Sealed behind titanium blast doors, Vault 0 becomes the unassailable throne "
				   "of your cybernetic dominion, watching over the Midwest with cold precision.";
		} else if(entered_vault) {
			body = "With the Calculator's core shattered, Vault 0's vast halls fall dark. "
				   "Brotherhood scribes spend generations salvaging its silent libraries, "
				   "reminded forever that humanity must chart its own destiny.";
		} else {
			body = "Cheyenne Mountain's ancient blast doors seal once more, guarding the secrets "
				   "of Vault 0 beneath the Colorado Rockies.";
		}
		slides.push_back({"Vault 0 — Legacy of Cheyenne Mountain", body, "end_movie.bik"});
	}

	return slides;
}

} // namespace game
