// This file is part of FreeFT. See license.txt for details.

#include "hud/host_setup.h"

#include "game/mp_options.h"
#include "gfx/drawing.h"
#include "hud/button.h"
#include "hud/edit_box.h"
#include "net/base.h"

#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>

namespace hud {

namespace {
	template <size_t N> int nextValue(const int (&values)[N], int cur) {
		for(size_t i = 0; i < N; i++)
			if(values[i] > cur)
				return values[i];
		return values[0];
	}

	const char *onOff(bool v) { return v ? "On" : "Off"; }

	string mapDisplayName(const string &file) {
		string stem = file;
		if(auto slash = stem.rfind('/'); slash != string::npos)
			stem = stem.substr(slash + 1);
		if(stem.size() > 4 && stem.ends_with(".xml"))
			stem.resize(stem.size() - 4);
		return stem;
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
}

string defaultServerName(const string &player_name) {
	string name = player_name.empty() ? string("Unnamed") : player_name;
	name += " Server";
	if(name.size() > 20)
		name.resize(20);
	return name;
}

HostSetupDialog::HostSetupDialog(const FRect &rect, int2 window_size, const string &player_name,
								 const string &password)
	: HudLayer(rect, HudLayer::slide_top), m_window_size(window_size) {
	setTitle("CREATE SERVER");
	setBackTexture("back/Multi");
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

	const float sp = (float)layer_spacing;
	const float bh = 17.0f;
	const float top = topOffset() + sp * 2.0f;
	const float w = rect.width();

	auto makeBtn = [&](const FRect &r, const string &label) -> PHudButton {
		PHudButton btn = make_shared<HudClickButton>(r);
		btn->setButtonStyle(HudButtonStyle::small);
		btn->setLabel(label);
		attach(btn);
		return btn;
	};

	float half = (w - sp * 3.0f) * 0.5f;
	m_name_box = make_shared<HudEditBox>(FRect(float2(sp, top), float2(sp + half, top + bh)), 20,
										 HudEditBox::mode_normal);
	m_name_box->setButtonStyle(HudButtonStyle::small);
	m_name_box->setLabel("Server Name: ");
	m_name_box->setText(m_config.m_server_name);
	attach(m_name_box);

	m_password_box = make_shared<HudEditBox>(
		FRect(float2(sp * 2.0f + half, top), float2(w - sp, top + bh)),
		net::limits::max_password_size, HudEditBox::mode_normal);
	m_password_box->setButtonStyle(HudButtonStyle::small);
	m_password_box->setLabel("Password (optional): ");
	m_password_box->setText(password);
	attach(m_password_box);

	// Map row spans the full width; options are laid out in two columns
	float y = top + bh + sp * 2.0f;
	m_rows.resize(row_count);
	m_rows[row_map] = makeBtn(FRect(float2(sp, y), float2(w - sp, y + bh)), "");
	y += bh + sp * 2.0f;
	int per_col = (row_count - 1 + 1) / 2;
	for(int r = 1; r < row_count; r++) {
		int idx = r - 1;
		int col = idx / per_col, line = idx % per_col;
		float x = sp + col * (half + sp);
		float ry = y + line * (bh + sp);
		m_rows[r] = makeBtn(FRect(float2(x, ry), float2(x + half, ry + bh)), "");
	}

	float by = rect.height() - sp - bh;
	m_btn_cancel = makeBtn(FRect(float2(w - sp - 90, by), float2(w - sp, by + bh)), "CANCEL");
	m_btn_ok = makeBtn(FRect(float2(w - sp * 2 - 180, by), float2(w - sp * 2 - 90, by + bh)), "OK");
	m_btn_ok->setAccelerator(InputKey::enter);

	applyMapLimits();
	refreshLabels();
}

HostSetupDialog::~HostSetupDialog() = default;

float HostSetupDialog::backAlpha() const { return alpha() * 0.85f; }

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

string HostSetupDialog::rowLabel(int row) const {
	const auto &opt = m_config.m_options;
	const auto &maps = game::mpMapInfos();
	const auto *info = maps.empty() ? nullptr : &maps[m_map_index];
	int type = info ? info->type : 1;
	static const char *los_names[] = {"Squad", "Team", "Off"};
	static const char *tod_names[] = {"Default", "Pre-Dawn", "Day", "Evening", "Night", "Random"};
	switch(row) {
	case row_map:
		return info ? format("Mission: %  (%, % players)", mapDisplayName(info->file),
							 gameTypeName(info->type), info->max_players) :
					  format("Mission: %", m_config.m_map_name);
	case row_max_clients:
		return format("Max Clients: %", m_config.m_max_players);
	case row_squad:
		return format("Max Squad Members: %", m_config.m_squad_size);
	case row_turn_based:
		return format("Turn Based: %", onOff(m_config.m_turn_based));
	case row_los:
		return format("Line of Sight: %", los_names[clamp(opt.line_of_sight, 0, 2)]);
	case row_time_of_day:
		return format("Time of Day: %", tod_names[clamp(opt.time_of_day, 0, 5)]);
	case row_friendly_fire:
		return format("Friendly Fire: %", opt.friendly_fire) + "%";
	case row_ap_regen:
		return format("AP Regeneration Rate: %", opt.ap_regen) + "%";
	case row_game_time:
		return m_config.m_time_limit > 0.0f ?
				   format("Game Time Limit: % min", (int)(m_config.m_time_limit / 60.0f)) :
				   string("Game Time Limit: None");
	case row_points_limit:
		return format("% Limit: %", game::mpPointsLimitLabel(type), m_config.m_score_limit);
	case row_game_points:
		return format("Game Points: %", m_config.m_point_budget);
	case row_num_games:
		return format("Number of Games: %", opt.num_games);
	case row_respawning:
		return format("Respawning: %", onOff(opt.respawning));
	case row_respawn_delay:
		return format("Respawn Delay: % sec", opt.respawn_delay);
	case row_turn_time:
		return opt.turn_time_limit > 0 ? format("Turn Time Limit: % sec", opt.turn_time_limit) :
										 string("Turn Time Limit: None");
	case row_squad_select:
		return opt.squad_select_time > 0 ?
				   format("Squad Select Timer: % sec", opt.squad_select_time) :
				   string("Squad Select Timer: None");
	case row_num_teams:
		return format("Number of Teams: %", opt.num_teams);
	case row_custom_chars:
		return format("Custom Characters: %", onOff(opt.custom_chars));
	case row_allow_xp:
		return format("Allow XP: %", onOff(opt.allow_xp));
	case row_team_observer:
		return format("Team Observer: %", onOff(opt.team_observer));
	case row_team_changes:
		return format("Allow Team Changes: %", onOff(opt.allow_team_changes));
	case row_bandwidth: {
		// gui_text optionsNet_bandwidth_slo / _lo / _med / _hi
		static const char *names[] = {"Super Low", "Low", "Medium", "High"};
		return format("Bandwidth: %", names[clamp(opt.bandwidth, 1, 4) - 1]);
	}
	}
	return {};
}

void HostSetupDialog::cycle(int row) {
	auto &opt = m_config.m_options;
	const auto &maps = game::mpMapInfos();
	switch(row) {
	case row_map:
		if(!maps.empty())
			m_map_index = (m_map_index + 1) % (int)maps.size();
		break;
	case row_max_clients: {
		int limit = maps.empty() ? 16 : max(2, maps[m_map_index].max_players);
		static const int values[] = {2, 4, 6, 8, 10, 12, 14, 16};
		int next = nextValue(values, m_config.m_max_players);
		m_config.m_max_players = next > limit ? 2 : next;
		break;
	}
	case row_squad:
		m_config.m_squad_size = m_config.m_squad_size % 6 + 1;
		break;
	case row_turn_based:
		m_config.m_turn_based = !m_config.m_turn_based;
		break;
	case row_los:
		opt.line_of_sight = (opt.line_of_sight + 1) % 3;
		break;
	case row_time_of_day:
		opt.time_of_day = (opt.time_of_day + 1) % 6;
		break;
	case row_friendly_fire: {
		static const int values[] = {0, 25, 50, 75, 100};
		opt.friendly_fire = opt.friendly_fire >= 100 ? 0 : nextValue(values, opt.friendly_fire);
		break;
	}
	case row_ap_regen: {
		static const int values[] = {25, 50, 75, 100, 125, 150, 175, 200};
		opt.ap_regen = nextValue(values, opt.ap_regen);
		break;
	}
	case row_game_time: {
		static const int values[] = {0, 300, 600, 900, 1200, 1800, 2700, 3600};
		int cur = (int)m_config.m_time_limit;
		m_config.m_time_limit = cur >= 3600 ? 0.0f : (float)nextValue(values, cur);
		break;
	}
	case row_points_limit:
		m_config.m_score_limit = m_config.m_score_limit >= 25 ? 1 : m_config.m_score_limit + 1;
		break;
	case row_game_points: {
		static const int values[] = {1000, 2000, 3000, 5000, 7500, 10000, 15000, 20000, 30000};
		m_config.m_point_budget = m_config.m_point_budget >= 30000 ?
									  1000 :
									  nextValue(values, m_config.m_point_budget);
		break;
	}
	case row_num_games:
		opt.num_games = opt.num_games >= 10 ? 1 : opt.num_games + 1;
		break;
	case row_respawning:
		opt.respawning = !opt.respawning;
		break;
	case row_respawn_delay: {
		static const int values[] = {0, 5, 10, 15, 20, 30, 45, 60};
		opt.respawn_delay = opt.respawn_delay >= 60 ? 0 : nextValue(values, opt.respawn_delay);
		break;
	}
	case row_turn_time: {
		static const int values[] = {0, 10, 20, 30, 45, 60, 90, 120};
		opt.turn_time_limit = opt.turn_time_limit >= 120 ? 0 : nextValue(values, opt.turn_time_limit);
		break;
	}
	case row_squad_select: {
		static const int values[] = {0, 30, 60, 90, 120, 180, 240, 300};
		opt.squad_select_time =
			opt.squad_select_time >= 300 ? 0 : nextValue(values, opt.squad_select_time);
		break;
	}
	case row_num_teams: {
		int limit = maps.empty() ? 2 : clamp((int)maps[m_map_index].teams.size(), 2, 8);
		opt.num_teams = opt.num_teams >= limit ? 2 : opt.num_teams + 1;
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
	case row_team_changes:
		opt.allow_team_changes = !opt.allow_team_changes;
		break;
	case row_bandwidth:
		opt.bandwidth = opt.bandwidth % 4 + 1;
		break;
	}
	applyMapLimits();
	refreshLabels();
}

void HostSetupDialog::refreshLabels() {
	for(int r = 0; r < row_count; r++)
		if(m_rows[r])
			m_rows[r]->setLabel(rowLabel(r));
}

bool HostSetupDialog::onInput(const InputEvent &event) {
	if(event.keyDown(InputKey::esc)) {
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
		m_accepted = true;
		setVisible(false);
		return true;
	}
	for(int r = 0; r < row_count; r++)
		if(m_rows[r] && event.source == m_rows[r].get()) {
			cycle(r);
			return true;
		}
	return false;
}

void HostSetupDialog::onDraw(Canvas2D &out) const {
	FRect back_quad((float2)m_window_size);
	out.addFilledRect(back_quad, mulAlpha(ColorId::black, m_visible_time * 0.75f));
	HudLayer::onDraw(out);
	if(!m_font)
		return;
	const FRect r = rect();
	const float sp = (float)layer_spacing;
	FontStyle hint{(IColor)mulAlpha(Color(175, 225, 175), alpha()),
				   (IColor)mulAlpha(ColorId::black, alpha()), HAlign::left, VAlign::center};
	FRect hint_rect(float2(r.x() + sp, r.ey() - sp - 17.0f), float2(r.ex() - 200.0f, r.ey() - sp));
	m_font->draw(out, hint_rect, hint, "Click an option to change it");
}

}
