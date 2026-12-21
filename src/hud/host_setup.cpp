// Copyright (C) 2026 Peter Dowdy
// This file is part of FreeFT. See license.txt for details.

#include "hud/host_setup.h"

#include "game/mp_options.h"
#include "hud/button.h"
#include "hud/edit_box.h"
#include "io/retail_widgets.h"
#include "net/base.h"
#include "sys/locale.h"
#include "sys/retail_markup.h"

#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>

namespace hud {

using io::retail_ui::text;

namespace {
	template <size_t N> int stepValue(const int (&values)[N], int cur, int dir) {
		int idx = 0;
		for(size_t i = 0; i < N; i++)
			if(values[i] <= cur)
				idx = (int)i;
		return values[(idx + dir + (int)N) % (int)N];
	}

	string onOff(bool v) { return v ? text("optionsNet_on", "On") : text("optionsNet_off", "Off"); }

	const Color s_yellow(255, 200, 0);	 // title
	// "<Fy>%s<C-> %s" labels: the retail text-box colour table (sys/retail_markup.h)
	const Color s_label(retail_markup::labelColor());
	const Color s_green(64, 255, 64);	 // retail entry / value text
	const Color s_hover(255, 240, 150);

	Color ma(Color c, float a) { return (Color)mulAlpha((FColor)c, a); }

	string mapStem(const string &file) {
		string stem = file;
		if(auto slash = stem.rfind('/'); slash != string::npos)
			stem = stem.substr(slash + 1);
		if(stem.size() > 4 && stem.ends_with(".xml"))
			stem.resize(stem.size() - 4);
		return stem;
	}

	string missionName(const game::MpMapInfo &info) {
		string stem = mapStem(info.file);
		return info.name_key.empty() ? stem : text(info.name_key.c_str(), stem.c_str());
	}

	const char *gameTypeName(int type) {
		switch(type) {
		case 2:
			return "Assault";
		case 3:
			return "Capture the Flag";
		case 4:
			return "Scavenger";
		default:
			return "Skirmish";
		}
	}

	// Black retail entry bar of CreateServer.zar: the art draws the bar, the box only the text
	class RetailEntryBox : public HudEditBox {
	  public:
		using HudEditBox::HudEditBox;
		Color textColor(bool = false) const override { return ma(s_green, alpha()); }
		Color backgroundColor() const override { return Color(0, 0, 0, 0); }
		Color borderColor() const override { return Color(0, 0, 0, 0); }

	  protected:
		// Retail entry text is the small green font, not the HUD stencil font
		void onUpdate(double time_diff) override {
			m_font = &res::getFont("liberation_16");
			HudEditBox::onUpdate(time_diff);
		}
	};

	// btn/small bar + LED (retail OK / CANCEL / DEFAULT)
	class RetailSmallButton : public HudClickButton {
	  public:
		RetailSmallButton(const FRect &rect, string label) : HudClickButton(rect) {
			setLabel(std::move(label));
		}

	  protected:
		void onDraw(Canvas2D &out) const override {
			io::retail_ui::drawSmallButton(out, rect(), label(), isHighlighted() || isEnabled());
		}
	};

	// One server option: yellow label, green value (retail "<Fy>%s<C-> %s"). Left click steps
	// forward, right click back (event value -1).
	class OptionRow : public HudClickButton {
	  public:
		OptionRow(const FRect &rect) : HudClickButton(rect, 1) {}
		string value;

	  protected:
		bool onInput(const InputEvent &event) override {
			if(!isGreyed() && event.mouseButtonDown(InputButton::right) && isMouseOver(event)) {
				playSound(HudSound::button);
				handleEvent(this, HudEvent::button_clicked, -1);
				return true;
			}
			return HudClickButton::onInput(event);
		}
		void onDraw(Canvas2D &out) const override {
			const auto &font = res::getFont("liberation_16");
			FRect r = rect();
			bool hover = isHighlighted() && !isGreyed();
			Color shadow = ma(Color(ColorId::black), alpha());
			res::drawText(font, out, r, {ma(hover ? s_hover : s_label, alpha()), shadow, HAlign::left,
							   VAlign::center},
					  label());
			res::drawText(font, out, r, {ma(isGreyed() ? Color(120, 140, 120) : s_green, alpha()),
							   shadow, HAlign::right, VAlign::center},
					  value);
		}
	};
}

// MEASURED (retail4, r4_mp2): the HOST box offers the player name as is ("Unnamed"); the
// multiplayerHostNameAppend " Server" suffix is not shown there
string defaultServerName(const string &player_name) {
	string name = player_name.empty() ? string("Unnamed") : player_name;
	if(name.size() > 20)
		name.resize(20);
	return name;
}

HostSetupDialog::HostSetupDialog(const FRect &rect, int2 window_size, const string &player_name,
								 const string &password)
	: HudLayer(rect, HudLayer::slide_top), m_window_size(window_size) {
	m_visible_time = 0.0f;

	m_config.m_console_mode = true;
	m_config.m_port = 54321;
	m_config.m_max_players = 16; // net.maxClients
	m_config.m_server_name = defaultServerName(player_name);
	m_config.m_password = password;
	m_config.m_game_mode_name = "auto";
	const auto &maps = game::mpMapInfos();
	m_map_index = 0;
	for(int i = 0; i < (int)maps.size(); i++)
		if(maps[i].file == "Skirmish/Junkyard.xml")
			m_map_index = i;
	m_config.m_map_name = maps.empty() ? string("Skirmish/Junkyard.xml") : maps[m_map_index].file;

	// CreateServer.zar (330x329): three label plates with black entry bars at y 95 / 169 / 243
	float2 host = hostArt().min() - rect.min();
	auto entry = [&](float y, int max_len, const string &value) {
		auto box = make_shared<RetailEntryBox>(
			FRect(host + float2(23, y), host + float2(306, y + 18)), max_len,
			HudEditBox::mode_normal);
		box->setText(value);
		attach(box);
		return box;
	};
	m_name_box = entry(95, 20, m_config.m_server_name);
	m_password_box = entry(169, net::limits::max_password_size, password);
	m_max_clients_box = entry(243, 2, toString(m_config.m_max_players));

	m_btn_ok = make_shared<RetailSmallButton>(
		FRect(host + float2(29, 283), host + float2(154, 307)), text("genericGui_ok", "OK"));
	m_btn_cancel = make_shared<RetailSmallButton>(
		FRect(host + float2(176, 283), host + float2(301, 307)), text("genericGui_cancel", "CANCEL"));
	m_btn_ok->setAccelerator(InputKey::enter);
	attach(m_btn_ok);
	attach(m_btn_cancel);

	// server_options.zar (800x600): column plates x 35..262 / 287..513 / 538..765, y 80..545
	float2 opt = optionsArt().min() - rect.min();
	static const float col_x[3] = {35.0f, 287.0f, 538.0f};
	auto placeRow = [&](int row, int col, float y) {
		auto btn = make_shared<OptionRow>(
			FRect(opt + float2(col_x[col] + 12, y), opt + float2(col_x[col] + 215, y + 20)));
		attach(btn);
		m_rows[row] = btn;
	};
	m_rows.resize(row_count);
	// Column 1: mission (retail "Mission ..." in game_setup) and the list options
	placeRow(row_map, 0, 96);
	placeRow(row_turn_based, 0, 440);
	placeRow(row_los, 0, 466);
	placeRow(row_bandwidth, 0, 492);
	// Column 2 / 3 in the order WGameOptionsWindow creates them
	int col2[] = {row_game_points,	 row_time_of_day, row_friendly_fire, row_ap_regen,
				  row_team_observer, row_allow_xp,	  row_custom_chars};
	int col3[] = {row_squad,	 row_num_games,	 row_respawning,	row_respawn_delay,
				  row_turn_time, row_game_time,	 row_points_limit, row_squad_select};
	for(int i = 0; i < (int)arraySize(col2); i++)
		placeRow(col2[i], 1, 96 + i * 30);
	for(int i = 0; i < (int)arraySize(col3); i++)
		placeRow(col3[i], 2, 96 + i * 30);

	m_btn_opt_default = make_shared<RetailSmallButton>(
		FRect(opt + float2(35, 557), opt + float2(160, 581)), text("optionsMenu_default", "DEFAULT"));
	m_btn_opt_ok = make_shared<RetailSmallButton>(
		FRect(opt + float2(489, 557), opt + float2(614, 581)), text("genericGui_ok", "OK"));
	m_btn_opt_cancel = make_shared<RetailSmallButton>(
		FRect(opt + float2(640, 557), opt + float2(765, 581)), text("genericGui_cancel", "CANCEL"));
	attach(m_btn_opt_default);
	attach(m_btn_opt_ok);
	attach(m_btn_opt_cancel);

	applyMapLimits();
	setPage(page_host);
}

HostSetupDialog::HostSetupDialog(const FRect &rect, int2 window_size,
								 const net::ServerConfig &config, Page page)
	: HostSetupDialog(rect, window_size, config.m_server_name, config.m_password) {
	m_single_page = true;
	m_config = config;
	const auto &maps = game::mpMapInfos();
	for(int i = 0; i < (int)maps.size(); i++)
		if(maps[i].file == config.m_map_name)
			m_map_index = i;
	m_name_box->setText(m_config.m_server_name);
	m_password_box->setText(m_config.m_password);
	m_max_clients_box->setText(toString(m_config.m_max_players));
	m_rows[row_map]->setGreyed(true);
	applyMapLimits();
	setPage(page);
}

HostSetupDialog::~HostSetupDialog() = default;

float HostSetupDialog::backAlpha() const { return alpha() * 0.85f; }

FRect HostSetupDialog::hostArt() const {
	float2 size(330, 329);
	float2 tl = (float2(m_window_size) - size) * 0.5f;
	return FRect(float2(std::floor(tl.x), std::floor(tl.y)), float2(std::floor(tl.x), std::floor(tl.y)) + size);
}

FRect HostSetupDialog::optionsArt() const {
	float2 size(800, 600);
	float2 tl = (float2(m_window_size) - size) * 0.5f;
	return FRect(float2(std::floor(tl.x), std::floor(tl.y)), float2(std::floor(tl.x), std::floor(tl.y)) + size);
}

void HostSetupDialog::setPage(Page page) {
	m_page = page;
	bool host = page == page_host;
	for(auto *w : {(HudWidget *)m_name_box.get(), (HudWidget *)m_password_box.get(),
				   (HudWidget *)m_max_clients_box.get(), (HudWidget *)m_btn_ok.get(),
				   (HudWidget *)m_btn_cancel.get()})
		w->setVisible(host, false);
	for(auto &row : m_rows)
		row->setVisible(!host, false);
	for(auto *w : {m_btn_opt_ok.get(), m_btn_opt_cancel.get(), m_btn_opt_default.get()})
		w->setVisible(!host, false);
	m_btn_ok->setAccelerator(host ? InputKey::enter : 0);
	m_btn_opt_ok->setAccelerator(host ? 0 : InputKey::enter);
	for(int r = 0; r < row_count; r++) {
		m_rows[r]->setLabel(rowLabel(r));
		static_cast<OptionRow *>(m_rows[r].get())->value = rowValue(r);
	}
}

void HostSetupDialog::applyMapLimits() {
	const auto &maps = game::mpMapInfos();
	if(maps.empty())
		return;
	const auto &info = maps[m_map_index];
	m_config.m_map_name = info.file;
	m_config.m_game_mode_name = "auto"; // the map header fixes the game type
	m_config.m_max_players = clamp(m_config.m_max_players, 2, max(2, info.max_players));
	int map_teams = clamp((int)info.teams.size(), 2, game::mp_max_teams);
	m_config.m_options.num_teams = clamp(m_config.m_options.num_teams, 2, map_teams);
}

void HostSetupDialog::setDefaults() {
	net::ServerConfig defaults;
	m_config.m_squad_size = defaults.m_squad_size;
	m_config.m_time_limit = defaults.m_time_limit;
	m_config.m_score_limit = defaults.m_score_limit;
	m_config.m_turn_based = defaults.m_turn_based;
	m_config.m_point_budget = defaults.m_point_budget;
	m_config.m_options = game::MpServerOptions();
	applyMapLimits();
}

string HostSetupDialog::rowLabel(int row) const { return optionLabel(row, m_config); }
string HostSetupDialog::rowValue(int row) const { return optionValue(row, m_config); }

string HostSetupDialog::optionLabel(int row, const net::ServerConfig &config) {
	const auto *info = game::findMpMap(config.m_map_name);
	int type = info ? info->type : 1;
	switch(row) {
	case row_map:
		return text("gameSetupChooseMission", "Mission ...");
	case row_turn_based:
		return text("optionsGame_turnBased", "Turn Based") + ":";
	case row_los:
		return text("optionsNet_LOS", "Line of Sight") + ":";
	case row_bandwidth:
		return text("optionsNet_bandwidth", "Bandwidth") + ":";
	case row_game_points:
		return text("optionsNet_gamePoints", "Game Points:");
	case row_time_of_day:
		return text("optionsNet_timeOfDay", "Time of day:");
	case row_friendly_fire:
		return text("optionsNet_friendlyFire", "Friendly Fire:");
	case row_ap_regen:
		return text("optionsNet_ctbSpeed", "AP Regeneration Rate:");
	case row_team_observer:
		return text("optionsNet_teamObserver", "Team Observer:");
	case row_allow_xp:
		return text("optionsNet_allowXP", "Allow XP:");
	case row_custom_chars:
		return text("optionsNet_customChars", "Custom Characters:");
	case row_squad:
		return text("optionsNet_maxMembers", "Max Squad Members:");
	case row_num_games:
		return text("optionsNet_numGames", "Number of Games:");
	case row_respawning:
		return text("optionsNet_respawning", "Respawning:");
	case row_respawn_delay:
		return text("optionsNet_respawnDelay", "Respawn Delay:");
	case row_turn_time:
		return text("optionsNet_turnTimeLimitOn", "Turn Time Limit:");
	case row_game_time:
		return text("optionsNet_gameTimeLimitOn", "Game Time Limit:");
	case row_points_limit:
		return format("% Limit:", game::mpPointsLimitLabel(type));
	case row_squad_select:
		return text("optionsNet_squadTimeLimit", "Squad Select Timer:");
	}
	return {};
}

string HostSetupDialog::optionValue(int row, const net::ServerConfig &m_config) {
	const auto &opt = m_config.m_options;
	const auto &maps = game::mpMapInfos();
	string secs = " " + text("abrev_seconds", "secs");
	switch(row) {
	case row_map:
		return {}; // drawn as the mission block below the row
	case row_turn_based:
	{
		// mp30: game.turnBasedMulti 0 / 1 / 2 with retail's labels (the game summary 0x485f20:
		// optionsGame_turnBased_off / _on / _team)
		static const char *keys[] = {"optionsGame_turnBased_off", "optionsGame_turnBased_on",
									 "optionsGame_turnBased_team"};
		static const char *names[] = {"Off (CTB)", "Individual", "Squad"};
		int i = clamp(m_config.m_turn_based, 0, 2);
		return text(keys[i], names[i]);
	}
	case row_los: {
		static const char *keys[] = {"optionsNet_LOS_squad", "optionsNet_LOS_team",
									 "optionsNet_LOS_all"};
		static const char *names[] = {"Squad", "Team", "Off"};
		int i = clamp(opt.line_of_sight, 0, 2);
		return text(keys[i], names[i]);
	}
	case row_bandwidth: {
		static const char *keys[] = {"optionsNet_bandwidth_slo", "optionsNet_bandwidth_lo",
									 "optionsNet_bandwidth_med", "optionsNet_bandwidth_hi"};
		static const char *names[] = {"Super Low", "Low", "Medium", "High"};
		int i = clamp(opt.bandwidth, 1, 4) - 1;
		return text(keys[i], names[i]);
	}
	case row_game_points:
		return toString(m_config.m_point_budget);
	case row_time_of_day: {
		static const char *keys[] = {"tod_default", "tod_predawn", "tod_day",
									 "tod_evening", "tod_night",   "tod_random"};
		static const char *names[] = {"Default", "Pre-Dawn", "Day", "Evening", "Night", "Random"};
		int i = clamp(opt.time_of_day, 0, 5);
		return text(keys[i], names[i]);
	}
	case row_friendly_fire:
		return stdFormat("%d%%", opt.friendly_fire);
	case row_ap_regen:
		return stdFormat("%.02f", opt.ap_regen / 100.0f);
	case row_team_observer:
		return onOff(opt.team_observer);
	case row_allow_xp:
		return onOff(opt.allow_xp);
	case row_custom_chars:
		return onOff(opt.custom_chars);
	case row_squad:
		return toString(m_config.m_squad_size);
	case row_num_games:
		return toString(opt.num_games);
	case row_respawning:
		return onOff(opt.respawning);
	case row_respawn_delay:
		return toString(opt.respawn_delay) + secs;
	case row_turn_time:
		return opt.turn_time_limit > 0 ? toString(opt.turn_time_limit) + secs : onOff(false);
	case row_game_time:
		return m_config.m_time_limit > 0.0f ?
				   format("% %", (int)(m_config.m_time_limit / 60.0f), text("abrev_minutes", "mins")) :
				   onOff(false);
	case row_points_limit:
		return toString(m_config.m_score_limit);
	case row_squad_select:
		return opt.squad_select_time > 0 ? toString(opt.squad_select_time) + secs : onOff(false);
	}
	(void)maps;
	return {};
}

vector<pair<string, string>> HostSetupDialog::infoLines(const net::ServerConfig &config) {
	// Retail WGameSetup info box (0x485f20): "<Fy>%s:<C-> %s" lines, mission first
	vector<pair<string, string>> out;
	auto strip = [](string label) {
		while(!label.empty() && (label.back() == ':' || label.back() == ' '))
			label.pop_back();
		return label;
	};
	const auto *info = game::findMpMap(config.m_map_name);
	if(info) {
		out.emplace_back(text("optionsNet_gameType", "Game Type"), gameTypeName(info->type));
		out.emplace_back(text("mission_maxPlayers", "Max Players"), toString(info->max_players));
		out.emplace_back(text("mission_name", "Name"), missionName(*info));
		out.emplace_back(text("mission_author", "Author"), info->author);
		out.emplace_back(text("mission_description", "Description"),
						 info->desc_key.empty() ? string() : text(info->desc_key.c_str(), ""));
	} else {
		out.emplace_back(text("mission_name", "Name"), mapStem(config.m_map_name));
	}
	static const Row rows[] = {row_turn_based,	  row_bandwidth,	row_los,		row_game_points,
							   row_time_of_day,	  row_friendly_fire, row_ap_regen,	row_team_observer,
							   row_allow_xp,	  row_custom_chars, row_squad,		row_num_games,
							   row_respawning,	  row_points_limit, row_turn_time, row_game_time};
	for(Row row : rows)
		out.emplace_back(strip(optionLabel(row, config)), optionValue(row, config));
	return out;
}

void HostSetupDialog::cycle(int row, int dir) {
	auto &opt = m_config.m_options;
	const auto &maps = game::mpMapInfos();
	auto wrap = [](int v, int lo, int hi) { return v < lo ? hi : v > hi ? lo : v; };
	switch(row) {
	case row_map:
		if(!maps.empty())
			m_map_index = (m_map_index + dir + (int)maps.size()) % (int)maps.size();
		break;
	case row_squad:
		m_config.m_squad_size = wrap(m_config.m_squad_size + dir, 1, 6);
		break;
	case row_turn_based:
		m_config.m_turn_based = wrap(m_config.m_turn_based + dir, 0, 2);
		break;
	case row_los:
		opt.line_of_sight = wrap(opt.line_of_sight + dir, 0, 2);
		break;
	case row_time_of_day: {
		// Retail list order (r5_mp_tod_list): Random, Default, Pre-Dawn, Day, Evening, Night
		static const int s_order[] = {5, 0, 1, 2, 3, 4};
		int pos = 0;
		for(int i = 0; i < 6; i++)
			if(s_order[i] == clamp(opt.time_of_day, 0, 5))
				pos = i;
		opt.time_of_day = s_order[wrap(pos + dir, 0, 5)];
		break;
	}
	case row_friendly_fire: {
		static const int values[] = {0, 25, 50, 75, 100};
		opt.friendly_fire = stepValue(values, opt.friendly_fire, dir);
		break;
	}
	case row_ap_regen: {
		static const int values[] = {25, 50, 75, 100, 125, 150, 175, 200};
		opt.ap_regen = stepValue(values, opt.ap_regen, dir);
		break;
	}
	case row_game_time: {
		static const int values[] = {0, 300, 600, 900, 1200, 1800, 2700, 3600};
		m_config.m_time_limit = (float)stepValue(values, (int)m_config.m_time_limit, dir);
		break;
	}
	case row_points_limit:
		m_config.m_score_limit = wrap(m_config.m_score_limit + dir, 1, 25);
		break;
	case row_game_points: {
		static const int values[] = {1000, 2000, 3000, 5000, 7500, 10000, 15000, 20000, 30000};
		m_config.m_point_budget = stepValue(values, m_config.m_point_budget, dir);
		break;
	}
	case row_num_games:
		opt.num_games = wrap(opt.num_games + dir, 1, 10);
		break;
	case row_respawning:
		opt.respawning = !opt.respawning;
		break;
	case row_respawn_delay: {
		static const int values[] = {0, 5, 10, 15, 20, 30, 45, 60};
		opt.respawn_delay = stepValue(values, opt.respawn_delay, dir);
		break;
	}
	case row_turn_time: {
		static const int values[] = {0, 10, 20, 30, 45, 60, 90, 120};
		opt.turn_time_limit = stepValue(values, opt.turn_time_limit, dir);
		break;
	}
	case row_squad_select: {
		static const int values[] = {0, 30, 60, 90, 120, 180, 240, 300};
		opt.squad_select_time = stepValue(values, opt.squad_select_time, dir);
		break;
	}
	case row_custom_chars:
		opt.custom_chars = !opt.custom_chars;
		break;
	case row_allow_xp:
		opt.allow_xp = !opt.allow_xp;
		break;
	case row_team_observer:
		opt.team_observer = !opt.team_observer;
		break;
	case row_bandwidth:
		opt.bandwidth = wrap(opt.bandwidth + dir, 1, 4);
		break;
	}
	applyMapLimits();
	setPage(m_page);
}

bool HostSetupDialog::onInput(const InputEvent &event) {
	if(event.keyDown(InputKey::esc)) {
		if(m_page == page_options && !m_single_page)
			setPage(page_host);
		else
			setVisible(false);
		return true;
	}
	return false;
}

bool HostSetupDialog::onEvent(const HudEvent &event) {
	if(event.type != HudEvent::button_clicked)
		return false;
	if(event.source == m_btn_cancel.get()) {
		setVisible(false);
		return true;
	}
	if(event.source == m_btn_ok.get()) {
		string name = m_name_box->text();
		if(name.size() < 4)
			name.append(4 - name.size(), '_');
		m_config.m_server_name = name;
		m_config.m_password = m_password_box->text();
		int clients = 0;
		for(char c : m_max_clients_box->text())
			if(c >= '0' && c <= '9')
				clients = clients * 10 + (c - '0');
		m_config.m_max_players = clamp(clients > 0 ? clients : 16, 2, 16);
		applyMapLimits();
		if(m_single_page) {
			m_accepted = true;
			setVisible(false);
		} else {
			setPage(page_options);
		}
		return true;
	}
	if(event.source == m_btn_opt_cancel.get()) {
		if(m_single_page)
			setVisible(false);
		else
			setPage(page_host);
		return true;
	}
	if(event.source == m_btn_opt_default.get()) {
		setDefaults();
		setPage(page_options);
		return true;
	}
	if(event.source == m_btn_opt_ok.get()) {
		m_accepted = true;
		setVisible(false);
		return true;
	}
	for(int r = 0; r < row_count; r++)
		if(event.source == m_rows[r].get() && !(m_single_page && r == row_map)) {
			cycle(r, event.value < 0 ? -1 : 1);
			return true;
		}
	return false;
}

void HostSetupDialog::onDraw(Canvas2D &out) const {
	float a = alpha();
	float2 slide = rect().min() - targetRect().min();
	Color shadow = ma(Color(ColorId::black), a);
	FontStyle title_style{ma(s_yellow, a), shadow, HAlign::center, VAlign::center};
	const auto &title_font = res::getFont("transformers_30");
	const auto &font = res::getFont("liberation_16");
	const auto &label_font = res::getFont("liberation_24");

	if(m_page == page_host) {
		FRect art = hostArt() + slide;
		io::retail_ui::drawGui(out, "back/CreateServer", art);
		out.setMaterial({});
		res::drawText(title_font, out, FRect(art.min() + float2(38, 18), art.min() + float2(292, 52)),
						title_style, text("multiplayerHostTitle", "HOST"));
		FontStyle label{ma(Color(225, 200, 120), a), shadow, HAlign::left, VAlign::center};
		const char *keys[] = {"multiplayerHostName", "multiplayerHostPassword",
							  "multiplayerHostMaxClients"};
		const char *names[] = {"Server Name:", "Password (optional):", "Max Clients:"};
		for(int i = 0; i < 3; i++) {
			float y = 66.0f + 74.0f * i;
			res::drawText(label_font, out, FRect(art.min() + float2(30, y), art.min() + float2(300, y + 26)),
							label, text(keys[i], names[i]));
		}
		return;
	}

	out.addFilledRect(FRect(float2(m_window_size)), ma(Color(ColorId::black), a));
	FRect art = optionsArt() + slide;
	io::retail_ui::drawGui(out, "back/server_options", art);
	out.setMaterial({});
	res::drawText(title_font, out, FRect(art.min() + float2(185, 28), art.min() + float2(615, 62)),
					title_style, text("mainMenu_options", "OPTIONS"));

	// Mission block (retail mission_name / mission_maxPlayers / mission_author /
	// mission_description, "<Fy>%s:<C-> %s")
	const auto &maps = game::mpMapInfos();
	if(!maps.empty()) {
		const auto &info = maps[m_map_index];
		float x = art.x() + 47.0f, w = 203.0f, y = art.y() + 122.0f;
		auto field = [&](const string &label, const string &value) {
			string l = label + ": ";
			res::drawText(font, out, float2(x, y), {ma(s_label, a), shadow}, l);
			float lw = font.evalExtents(l).width();
			res::drawText(font, out, float2(x + lw, y), {ma(s_green, a), shadow}, value);
			y += 20.0f;
		};
		field(text("mission_name", "Name"), missionName(info));
		field(text("optionsNet_gameType", "Game Type"), gameTypeName(info.type));
		field(text("mission_maxPlayers", "Max Players"), toString(info.max_players));
		field(text("mission_author", "Author"), info.author);
		res::drawText(font, out, float2(x, y), {ma(s_label, a), shadow},
				  text("mission_description", "Description") + ":");
		y += 20.0f;
		string desc = info.desc_key.empty() ? string() : text(info.desc_key.c_str(), "");
		res::drawText(font, out, float2(x, y), {ma(s_green, a), shadow},
				  io::retail_ui::wrap(font, desc, w));
	}
}

}
