// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "hud/multi_player_menu.h"

#include "gfx/drawing.h"
#include "hud/edit_box.h"
#include "hud/grid.h"
#include "net/client.h"
#include "net/socket.h"
#include "sys/config.h"

#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>

using namespace net;

//#define GEN_RANDOM

namespace hud {

namespace {

	const float2 s_button_size(17, 17);
	static const Color s_error_color =
		(Color)lerp((FColor)ColorId::red, (FColor)ColorId::white, 0.5f);

	Address parseDirectAddress(const string &str) {
		constexpr int default_port = 54321;
		size_t start = 0;
		while(start < str.size() && (str[start] == ' ' || str[start] == '\t'))
			start++;
		size_t end = str.size();
		while(end > start && (str[end - 1] == ' ' || str[end - 1] == '\t'))
			end--;
		string trimmed = str.substr(start, end - start);
		if(trimmed.empty())
			return Address();

		string host = trimmed;
		int port = default_port;
		auto colon = trimmed.rfind(':');
		if(colon != string::npos) {
			host = trimmed.substr(0, colon);
			string port_str = trimmed.substr(colon + 1);
			if(port_str.empty())
				return Address();
			for(char c : port_str)
				if(c < '0' || c > '9')
					return Address();
			port = atoi(port_str.c_str());
			if(port <= 0 || port > 65535)
				return Address();
		}
		if(host.empty())
			return Address();

		auto ip = net::resolveName(host);
		if(!ip)
			return Address();
		return Address(*ip, (u16)port);
	}

}

enum ButtonType {
	button_close,
	button_up,
	button_down,
	button_refresh,
	button_connect,
	button_direct_connect,
	button_lan_scan,
	button_squad_builder,
	button_password,
	button_nickname,
	button_direct_address,
};

MultiPlayerMenu::MultiPlayerMenu(const FRect &rect, int2 window_size)
	: HudLayer(rect, HudLayer::slide_top), m_please_refresh(true), m_window_size(window_size) {
	int spacing = layer_spacing;

	setTitle("Connecting to server:");
	setBackTexture("back/Multi");
	m_visible_time = 0.0f;

	m_waiting_for_refresh = false;
	m_waiting_to_connect = false;

	m_last_refresh_time = -1.0;
	m_last_connect_time = -1.0;

	FRect button_rect(s_button_size);
	button_rect += float2(rect.width() - spacing, rect.height() - spacing) - button_rect.size();

	PHudButton button_close = make_shared<HudClickButton>(button_rect);
	button_close->setIcon(HudIcon::close);

	button_rect -= float2(s_button_size.x + spacing * 2, 0.0f);
	PHudButton button_down = make_shared<HudClickButton>(button_rect);
	button_down->setIcon(HudIcon::down_arrow);
	button_down->setAccelerator(InputKey::pagedown);

	button_rect -= float2(s_button_size.x + spacing * 2, 0.0f);
	PHudButton button_up = make_shared<HudClickButton>(button_rect);
	button_up->setIcon(HudIcon::up_arrow);
	button_up->setAccelerator(InputKey::pageup);

	button_rect -= float2(s_button_size.x + spacing * 2, 0.0f);
	button_rect = button_rect.enlarge({50, 0}, {});
	PHudButton button_refresh = make_shared<HudClickButton>(button_rect);
	button_refresh->setLabel("refresh");

	button_rect -= float2(button_rect.width() + spacing * 2, 0.0f);
	button_rect = button_rect.enlarge({20, 0}, {});
	PHudButton button_connect = make_shared<HudClickButton>(button_rect);
	button_connect->setLabel("connect");
	button_connect->setAccelerator(InputKey::enter);

	button_rect = FRect(float2(185, s_button_size.y));
	button_rect += float2(rect.width() - button_rect.width() - spacing, spacing + topOffset());
	m_password = make_shared<HudEditBox>(button_rect, net::limits::max_password_size);
	m_password->setLabel("Pass: ");

	button_rect -= float2(button_rect.width() + spacing * 2, 0.0f);
	button_rect = {{button_rect.ex() - 230, button_rect.y()}, button_rect.max()};
	m_nick_name = make_shared<HudEditBox>(button_rect, net::limits::max_nick_name_size,
										  HudEditBox::mode_nick);
	m_nick_name->setLabel("Nick: ");
	m_nick_name->setText("random_dude");

	FRect direct_rect(float2(290, s_button_size.y));
	direct_rect += float2(spacing, spacing * 2 + topOffset() + s_button_size.y);
	m_direct_address = make_shared<HudEditBox>(direct_rect, 64, HudEditBox::mode_normal);
	m_direct_address->setLabel("Direct: ");
	m_direct_address->setText("127.0.0.1:54321");

	FRect direct_btn_rect(float2(90, s_button_size.y));
	direct_btn_rect += float2(direct_rect.ex() + spacing * 2, direct_rect.y());
	PHudButton button_direct_connect = make_shared<HudClickButton>(direct_btn_rect);
	button_direct_connect->setLabel("Connect");

	FRect lan_btn_rect(float2(90, s_button_size.y));
	lan_btn_rect += float2(direct_btn_rect.ex() + spacing * 2, direct_rect.y());
	PHudButton button_lan_scan = make_shared<HudClickButton>(lan_btn_rect);
	button_lan_scan->setLabel("LAN Scan");

	FRect squad_btn_rect(float2(125, s_button_size.y));
	squad_btn_rect += float2(lan_btn_rect.ex() + spacing * 2, direct_rect.y());
	PHudButton button_squad_builder = make_shared<HudClickButton>(squad_btn_rect);
	button_squad_builder->setLabel("Squad Builder");

	FRect sub_rect(rect.size());
	sub_rect = sub_rect.inset(float2(spacing, spacing * 3 + topOffset() + s_button_size.y * 2),
							  float2(spacing, spacing * 2 + s_button_size.y));
	m_grid = make_shared<HudGrid>(sub_rect);

	m_grid->addColumn("Server name", 150.0f);
	m_grid->addColumn("Map name", 150.0f);
	m_grid->addColumn("Num players", 80.0f);
	m_grid->addColumn("Game mode", 80.0f);
	m_grid->addColumn("Ping", 50.0f);
	attach(m_grid);

	m_buttons.push_back(button_close);
	m_buttons.push_back(button_up);
	m_buttons.push_back(button_down);
	m_buttons.push_back(button_refresh);
	m_buttons.push_back(button_connect);
	m_buttons.push_back(button_direct_connect);
	m_buttons.push_back(button_lan_scan);
	m_buttons.push_back(button_squad_builder);
	m_buttons.push_back(m_password);
	m_buttons.push_back(m_nick_name);
	m_buttons.push_back(m_direct_address);

	for(auto &button : m_buttons) {
		button->setButtonStyle(HudButtonStyle::small);
		attach(button);
	}

	m_client.reset(new net::Client());
}

MultiPlayerMenu::~MultiPlayerMenu() = default;

float MultiPlayerMenu::backAlpha() const { return alpha() * 0.6f; }

bool MultiPlayerMenu::onInput(const InputEvent &event) {
	if(m_squad_builder) {
		m_squad_builder->handleInput(event);
		return true;
	}
	if(event.keyDown(InputKey::esc)) {
		setVisible(false);
		return true;
	}

	return false;
}

void MultiPlayerMenu::openSquadBuilder() {
	m_lobby_state.ensurePlayer(0, m_nick_name ? m_nick_name->text() : string("LocalPlayer"));
	FRect dlg_rect(float2(640, 360));
	dlg_rect += float2(m_window_size) * 0.5f - dlg_rect.size() * 0.5f;
	m_squad_builder = make_shared<SquadBuilderDialog>(dlg_rect, m_window_size, &m_lobby_state, 0);
}

bool MultiPlayerMenu::onEvent(const HudEvent &event) {
	if(event.type == HudEvent::button_clicked) {
		if(event.source == m_buttons[button_close]) {
			setVisible(false);
		}
		if(event.source == m_buttons[button_up])
			m_grid->scroll(-m_grid->numVisibleRows());
		if(event.source == m_buttons[button_down])
			m_grid->scroll(+m_grid->numVisibleRows());
		if(event.source == m_buttons[button_refresh]) {
			m_please_refresh = true;
		}
		if(event.source == m_buttons[button_connect] && m_client) {
			if(m_grid->selectedRow() != -1)
				connectToAddress(m_servers[m_grid->selectedRow()].address);
		}
		if(event.source == m_buttons[button_direct_connect] && m_client) {
			Address address = parseDirectAddress(m_direct_address->text());
			if(!address.isValid()) {
				setMessage("Invalid server address (use host[:port])", s_error_color);
			} else {
				connectToAddress(address);
			}
		}
		if(event.source == m_buttons[button_lan_scan] && m_client) {
			triggerLanScan();
		}
		if(event.source == m_buttons[button_squad_builder]) {
			openSquadBuilder();
		}

		return true;
	}

	return false;
}

void MultiPlayerMenu::connectToAddress(const Address &address) {
	if(!m_client || getTime() - m_last_connect_time <= 1.0)
		return;

	if(m_nick_name->text().size() < net::limits::min_nick_name_size) {
		setMessage(format("Nick name should have at least % characters",
						  (int)net::limits::min_nick_name_size),
				   s_error_color);
		return;
	}

	if(address.isValid()) {
		if(auto *local_player = m_lobby_state.findPlayer(0))
			local_player->nick_name = m_nick_name->text();
		m_last_connect_time = getTime();
		m_client->connect(address, m_nick_name->text(), m_password->text());
		m_waiting_to_connect = true;
		setMessage(format("Connecting to %...", address.toString()), ColorId::white);
	}
}

void MultiPlayerMenu::onUpdate(double time_diff) {
	HudLayer::onUpdate(time_diff);
	if(m_squad_builder) {
		m_squad_builder->update(time_diff);
		if(!m_squad_builder->isVisible() && !m_squad_builder->isShowing()) {
			m_squad_builder.reset();
			if(const auto *local_player = m_lobby_state.findPlayer(0);
			   local_player && !local_player->squad.empty()) {
				setMessage(format("Custom squad ready: % unit(s), % Team",
								  (int)local_player->squad.size(),
								  local_player->team == 0 ? "Red" : "Blue"),
						   ColorId::white);
			}
		}
	}
	updateLobbyData();

	m_buttons[button_connect]->setGreyed(!m_client || m_grid->selectedRow() == -1);
	m_buttons[button_direct_connect]->setGreyed(!m_client || m_direct_address->text().empty());
	m_buttons[button_up]->setGreyed(m_grid->scrollPos() == 0);
	m_buttons[button_down]->setGreyed(m_grid->scrollPos() + m_grid->numVisibleRows() >=
									  m_grid->numRows());

	if(m_waiting_to_connect && m_client) {
		if(m_client->mode() == Client::Mode::waiting_for_world_update) {
			m_waiting_to_connect = false;
		} else if(m_client->mode() == Client::Mode::refused) {
			setMessage(format("Connection refused: %", describe(m_client->refuseReason())),
					   s_error_color);
			m_waiting_to_connect = false;
		} else if(getTime() - m_last_connect_time > 5.0) {
			setMessage("Error while connecting to server...", s_error_color);
			m_waiting_to_connect = false;
		}
	}
}

void MultiPlayerMenu::triggerLanScan() {
	if(!m_client)
		return;
	m_client->sendLanProbe();
	setMessage("Scanning LAN for FreeFT servers...", ColorId::white);
}

void MultiPlayerMenu::updateLobbyData() {
	if(!m_client)
		return;

#ifdef GEN_RANDOM
	if(!m_please_refresh)
		return;
	m_please_refresh = false;
	m_servers.clear();

	vector<const char *> snames = {"Maxx server", "Maxx server", "Poly killers", "Hello kitty fans",
								   "Duck hunters"};
	vector<const char *> mnames = {"City carnage", "Bunker assault", "Motor sports", "Crypt #13",
								   "Desert"};

	for(int n = 0; n < 30; n++) {
		ServerInfo info;
		info.game_mode = (game::GameModeId)(rand() % game::GameModeId::count);
		info.max_players = rand() % 2 ? rand() % 2 ? 4 : 8 : 16;
		info.num_players = rand() % info.max_players + 1;
		info.ping = rand() % 2 ? rand() % 200 : rand() % 500;
		info.map_name = mnames[rand() % mnames.size()];
		info.server_name = format("% #%", snames[rand() % snames.size()], rand() % 4 + 1);
		m_servers.push_back(info);
	}

	updateGrid();
	return;
#endif

	if(m_please_refresh && getTime() - m_last_refresh_time > 1.0) {
		m_servers.clear();
		updateGrid();
		m_client->requestLobbyData();
		m_client->sendLanProbe();
		m_last_refresh_time = getTime();
		m_please_refresh = false;
		m_waiting_for_refresh = true;
	}

	m_client->beginFrame();
	m_client->finishFrame();

	auto mergeServers = [&](const vector<pair<ServerStatusChunk, int>> &incoming, bool clear_old) {
		int index = m_grid->selectedRow();
		Address sel_address = m_servers.inRange(index) ? m_servers[index].address : Address();

		if(clear_old) {
			vector<ServerInfo> old_servers = std::move(m_servers);
			m_servers.clear();
			for(const auto &entry : incoming) {
				ServerInfo new_info;
				((net::ServerStatusChunk &)new_info) = entry.first;
				new_info.ping = entry.second;
				if(new_info.ping <= 0) {
					for(const auto &old : old_servers) {
						if(old.address == new_info.address && old.ping > 0) {
							new_info.ping = old.ping;
							break;
						}
					}
				}
				m_servers.push_back(std::move(new_info));
			}
		} else {
			for(const auto &entry : incoming) {
				bool updated = false;
				for(auto &existing : m_servers) {
					if(existing.address == entry.first.address) {
						((net::ServerStatusChunk &)existing) = entry.first;
						if(entry.second > 0)
							existing.ping = entry.second;
						updated = true;
						break;
					}
				}
				if(!updated) {
					ServerInfo new_info;
					((net::ServerStatusChunk &)new_info) = entry.first;
					new_info.ping = entry.second;
					m_servers.push_back(std::move(new_info));
				}
			}
		}

		updateGrid();
		if(sel_address.isValid()) {
			for(int n = 0; n < (int)m_servers.size(); n++)
				if(m_servers[n].address == sel_address)
					m_grid->selectRow(n);
		}
	};

	vector<pair<ServerStatusChunk, int>> lan_data;
	if(m_client->pollLanResponses(lan_data) && !lan_data.empty()) {
		m_waiting_for_refresh = false;
		mergeServers(lan_data, false);
		setMessage(format("Found % LAN server(s)", (int)lan_data.size()), ColorId::white);
	}

	vector<ServerStatusChunk> new_data;
	if(m_client->getLobbyData(new_data)) {
		m_waiting_for_refresh = false;

		if(new_data.empty() && m_servers.empty()) {
			setMessage("No servers active", ColorId::white);
		}

		vector<pair<ServerStatusChunk, int>> lobby_entries;
		lobby_entries.reserve(new_data.size());
		for(auto &chunk : new_data) {
			if(chunk.address.isValid())
				m_client->sendDirectLanProbe(chunk.address);
			lobby_entries.emplace_back(std::move(chunk), m_client->pingMs());
		}
		mergeServers(lobby_entries, false);
	}

	if(m_waiting_for_refresh && getTime() - m_last_refresh_time > 5.0) {
		if(m_servers.empty())
			setMessage("No lobby or LAN servers found...", s_error_color);
		m_waiting_for_refresh = false;
	}
}

void MultiPlayerMenu::updateGrid() {
	m_grid->clearRows();
	for(int n = 0; n < (int)m_servers.size(); n++) {
		m_grid->addRow(n);
		for(int c = 0; c < m_grid->numColumns(); c++)
			m_grid->setCell(n, c, cellText(n, c));
	}
}

void MultiPlayerMenu::onDraw(Canvas2D &out) const {
	FRect back_quad((float2)m_window_size);

	out.addFilledRect(back_quad, mulAlpha(ColorId::black, m_visible_time * 0.8f));
	HudLayer::onDraw(out);

	bool drew_message = false;
	if(!m_message.empty()) {
		double msg_time = getTime() - m_message_time;
		double alpha = min(1.0, 5.0 - msg_time);

		if(msg_time < 5.0) {
			FontStyle style{(IColor)mulAlpha(m_message_color, alpha),
							(IColor)mulAlpha(ColorId::black, alpha), HAlign::left, VAlign::bottom};
			m_font->draw(out, rect() + float2(spacing, 0.0f), style, m_message);
			drew_message = true;
		}
	}
	if(!drew_message) {
		double hint_alpha = (double)m_visible_time * 0.8;
		FontStyle style{(IColor)mulAlpha(ColorId::white, hint_alpha),
						(IColor)mulAlpha(ColorId::black, hint_alpha), HAlign::left, VAlign::bottom};
		m_font->draw(out, rect() + float2(spacing, 0.0f), style,
					 "Modes: deathmatch | skirmish | ctf | assault | scavenger (squad 1-6)");
	}
	if(m_squad_builder)
		m_squad_builder->draw(out);
}

const string MultiPlayerMenu::cellText(int server_id, int col_id) const {
	DASSERT(server_id >= 0 && server_id < (int)m_servers.size());
	const auto &row = m_servers[server_id];

	if(col_id == 0)
		return row.server_name;
	else if(col_id == 1)
		return row.map_name;
	else if(col_id == 2)
		return format("% / %", row.num_players, row.max_players);
	else if(col_id == 3)
		return toString(row.game_mode);
	else if(col_id == 4)
		return row.ping > 0 ? format("% ms", row.ping) : string("-");

	return string();
}

void MultiPlayerMenu::setMessage(const string &message, Color color) {
	m_message = message;
	m_message_time = getTime();
	m_message_color = color;
}

bool MultiPlayerMenu::isClientReady() const {
	return m_client && m_client->mode() == Client::Mode::waiting_for_world_update;
}

net::PClient &&MultiPlayerMenu::getClient() { return std::move(m_client); }

}
