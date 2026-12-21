// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "hud/multi_player_menu.h"

#include "game/mp_options.h"
#include "game/mp_screens.h"
#include "gfx/drawing.h"
#include "hud/edit_box.h"
#include "hud/grid.h"
#include "io/retail_widgets.h"
#include "res_manager.h"
#include "sys/locale.h"
#include "net/client.h"
#include "net/socket.h"
#include "sys/config.h"

#include <fwk/gfx/canvas_2d.h>
#include <fwk/gfx/font.h>

#ifdef _WIN32
#include <cstdlib>
#else
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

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

	// Retail Network Configuration (back/Multi, r4_mp1), offsets in the 800x600 frame
	const FRect s_name_field(22, 97, 318, 120);		   // "Enter Name:" plate at (40,77)
	const FRect s_ip_field(568, 382, 764, 403);		   // "Optional Server IP:" at (390,390)
	const FRect s_server_list(399, 101, 775, 345);	   // "Name" (401) / "Players" (620) header
	const FRect s_back_btn(20, 437, 260, 477), s_host_btn(280, 437, 520, 477),
		s_join_btn(540, 437, 780, 477);					   // btn/big plates
	const FRect s_create_btn(180, 326, 330, 348), s_edit_btn(180, 358, 330, 380); // btn/med
	const Color s_label_col(230, 200, 75), s_crt_green(60, 248, 0);

	// Retail lamp plate (btn/big or btn/med art + lamp) with its label 32 px in, #E6C84B
	class RetailPlateButton : public HudClickButton {
	  public:
		RetailPlateButton(const FRect &rect, string label, bool big) : HudClickButton(rect), m_big(big) {
			setLabel(std::move(label));
		}

	  protected:
		void onDraw(Canvas2D &out) const override {
			FRect r = rect();
			FColor tint = isGreyed() ? FColor(0.45f, 0.45f, 0.45f, 1.0f) : FColor(1, 1, 1, 1);
			if(auto bar = res::getGuiTexture(m_big ? "btn/big/1" : "btn/med/1")) {
				out.setMaterial({bar, IColor(tint), SimpleBlendingMode::normal});
				out.addFilledRect(FRect(r.min(), r.min() + float2(bar->size2D())));
			}
			bool down = isHighlighted() && !isGreyed();
			if(auto led = res::getGuiTexture(m_big ? (down ? "btn/big/Dn" : "btn/big/Up") :
													 (down ? "btn/med/dn" : "btn/med/up"))) {
				out.setMaterial({led, IColor(tint), SimpleBlendingMode::normal});
				out.addFilledRect(FRect(r.min(), r.min() + float2(led->size2D())));
			}
			out.setMaterial({});
			auto &font = res::getFont(m_big ? "transformers_30" : "transformers_20");
			Color col = isGreyed() ? Color(110, 100, 70) : s_label_col;
			res::drawText(font, out, FRect(r.x() + (m_big ? 54.0f : 32.0f), r.y(), r.ex(), r.ey()),
					  {col, ColorId::black, HAlign::left, VAlign::center}, label());
		}
		bool m_big;
	};

	// Text in a black bar of the art: green CRT text, no box
	class RetailFieldBox : public HudEditBox {
	  public:
		using HudEditBox::HudEditBox;
		Color textColor(bool = false) const override { return s_crt_green; }
		Color backgroundColor() const override { return Color(0, 0, 0, 0); }
		Color borderColor() const override { return Color(0, 0, 0, 0); }

	  protected:
		void onUpdate(double time_diff) override {
			m_font = &res::getFont("liberation_16");
			HudEditBox::onUpdate(time_diff);
		}
	};
}

// Draws the menu's popups after its children (the list and the plates stay visible behind the
// JOIN password box and the error box, r6_mpB_pwprompt / r6_mpB_wrongpw)
class MultiPlayerMenu::PopupOverlay : public HudWidget {
  public:
	PopupOverlay(const MultiPlayerMenu *menu) : HudWidget(FRect(0, 0, 1, 1)), m_menu(menu) {}

  protected:
	void onDraw(Canvas2D &out) const override {
		// The parent's children are drawn translated by its rect; the popups use window
		// coordinates
		float2 o = m_menu->rect().min();
		out.pushViewMatrix();
		out.mulViewMatrix(translation(-o.x, -o.y, 0.0f));
		m_menu->drawPopups(out);
		out.popViewMatrix();
	}
	const MultiPlayerMenu *m_menu;
};

enum ButtonType {
	button_close,
	button_up,
	button_down,
	button_refresh,
	button_connect,
	button_host,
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

	// Retail layout (r4_mp1): the title is drawn on the art's plate (onDraw)
	setBackTexture("back/Multi");
	m_visible_time = 0.0f;

	m_waiting_for_refresh = false;
	m_waiting_to_connect = false;
	m_pending_host_connect = false;

	m_last_refresh_time = -1.0;
	m_last_connect_time = -1.0;
	m_host_start_time = -1.0;

	auto retail = [](const char *key, const char *def) { return string(locale::get(key, def)); };
	auto upper = [](string t) {
		for(char &c : t)
			c = (char)std::toupper((unsigned char)c);
		return t;
	};
	// FreeFT-only controls (close / scroll / refresh / connect-to-address / LAN scan buttons,
	// the password box) are not on the retail screen: the list refreshes on its own, JOIN
	// connects (to the Optional Server IP when no server is selected), a passworded server asks
	// for the password (Requires Password:), HOST asks for it in the HOST box.
	auto hidden = [](PHudButton b) {
		b->setVisible(false, false);
		return b;
	};
	PHudButton button_close = make_shared<RetailPlateButton>(s_back_btn, retail("genericGui_back", "BACK"), true);
	button_close->setAccelerator(InputKey::esc);
	PHudButton button_up = hidden(make_shared<HudClickButton>(FRect(0, 0, 1, 1)));
	PHudButton button_down = hidden(make_shared<HudClickButton>(FRect(0, 0, 1, 1)));
	PHudButton button_refresh = hidden(make_shared<HudClickButton>(FRect(0, 0, 1, 1)));
	PHudButton button_connect = make_shared<RetailPlateButton>(s_join_btn, upper(retail("multiplayerJoin", "Join")), true);
	PHudButton button_host = make_shared<RetailPlateButton>(s_host_btn, upper(retail("multiplayerHost", "Host")), true);
	PHudButton button_direct_connect = hidden(make_shared<HudClickButton>(FRect(0, 0, 1, 1)));
	PHudButton button_lan_scan = hidden(make_shared<HudClickButton>(FRect(0, 0, 1, 1)));
	PHudButton button_squad_builder =
		make_shared<RetailPlateButton>(s_create_btn, retail("multiplayer_createChar", "Create Char."), false);
	m_edit_char = make_shared<RetailPlateButton>(s_edit_btn, retail("multiplayer_editChar", "Edit Char."), false);

	m_password = make_shared<HudEditBox>(FRect(0, 0, 1, 1), net::limits::max_password_size);
	m_password->setVisible(false, false);

	m_nick_name = make_shared<RetailFieldBox>(s_name_field, net::limits::max_nick_name_size,
											   HudEditBox::mode_nick);
	// misc.playerName / misc.lastIP persist across sessions (1.27)
	Config saved_cfg("game");
	m_nick_name->setText(saved_cfg.player_name.empty() ? string("Unnamed") : saved_cfg.player_name);

	m_direct_address = make_shared<RetailFieldBox>(s_ip_field, 64, HudEditBox::mode_normal);
	m_direct_address->setText(saved_cfg.last_ip);

	m_grid = make_shared<HudGrid>(s_server_list);
	m_grid->setRetailStyle(true);
	m_grid->addColumn(locale::get("multiplayerTitleName", "Name"), 219.0f);
	m_grid->addColumn(locale::get("multiplayerTitlePlayers", "Players"), 155.0f);
	attach(m_grid);

	m_buttons.push_back(button_close);
	m_buttons.push_back(button_up);
	m_buttons.push_back(button_down);
	m_buttons.push_back(button_refresh);
	m_buttons.push_back(button_connect);
	m_buttons.push_back(button_host);
	m_buttons.push_back(button_direct_connect);
	m_buttons.push_back(button_lan_scan);
	m_buttons.push_back(button_squad_builder);
	m_buttons.push_back(m_password);
	m_buttons.push_back(m_nick_name);
	m_buttons.push_back(m_direct_address);
	m_buttons.push_back(m_edit_char);

	for(auto &button : m_buttons)
		attach(button);
	attach(make_shared<PopupOverlay>(this));

	m_client.reset(new net::Client());
}

MultiPlayerMenu::~MultiPlayerMenu() = default;

float MultiPlayerMenu::backAlpha() const { return alpha() * 0.6f; }

bool MultiPlayerMenu::onInput(const InputEvent &event) {
	if(m_error_box) {
		m_error_box->handleInput(event);
		return true;
	}
	if(m_join_prompt) {
		m_join_prompt->handleInput(event);
		return true;
	}
	if(m_host_setup) {
		m_host_setup->handleInput(event);
		return true;
	}
	if(m_mp_equip) {
		m_mp_equip->handleInput(event);
		return true;
	}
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

bool MultiPlayerMenu::textFieldAt(float2 pos) const {
	if(m_mp_equip)
		return false;
	for(const HudWidget *dialog : {(const HudWidget *)m_error_box.get(),
								   (const HudWidget *)m_join_prompt.get(),
								   (const HudWidget *)m_host_setup.get(),
								   (const HudWidget *)m_squad_builder.get()})
		if(dialog)
			return dialog->textFieldAt(pos);
	return HudWidget::textFieldAt(pos);
}

void MultiPlayerMenu::setMenuControlsVisible(bool visible) {
	if(m_grid)
		m_grid->setVisible(visible, false);
	for(auto &button : m_buttons)
		if(button)
			button->setVisible(visible, false);
}

void MultiPlayerMenu::openSquadBuilder() {
	m_lobby_state.ensurePlayer(0, m_nick_name ? m_nick_name->text() : string("LocalPlayer"));
	// Team names / count of the selected server's map (retail <mph> header); up to 8 teams
	if(m_grid && m_servers.inRange(m_grid->selectedRow()))
		m_lobby_state.setMapName(m_servers[m_grid->selectedRow()].map_name);
	int map_teams = game::mpMapTeamCount(m_lobby_state.mapName());
	m_lobby_state.setNumTeams(map_teams > 0 ? map_teams : game::mp_max_teams);
	if(m_buttons.inRange(button_squad_builder) && m_buttons[button_squad_builder]) {
		m_buttons[button_squad_builder]->setEnabled(false, false);
		m_buttons[button_squad_builder]->setHighlighted(false, false);
	}
	setMenuControlsVisible(false);
	FRect dlg_rect(float2(640, 360));
	dlg_rect += float2(m_window_size) * 0.5f - dlg_rect.size() * 0.5f;
	m_squad_builder = make_shared<SquadBuilderDialog>(dlg_rect, m_window_size, &m_lobby_state, 0);
	m_squad_builder->layout();
	// The store only with the server's Custom Characters on (unknown server: off)
	m_squad_builder->setCustomChars(m_grid && m_servers.inRange(m_grid->selectedRow()) &&
									m_servers[m_grid->selectedRow()].custom_chars);
}

void MultiPlayerMenu::rememberPlayer() const {
	Config cfg("game");
	cfg.player_name = m_nick_name ? m_nick_name->text() : cfg.player_name;
	if(m_direct_address && !m_direct_address->text().empty())
		cfg.last_ip = m_direct_address->text();
	cfg.save();
}

void MultiPlayerMenu::hostLocalServer() {
	if(!m_client)
		return;
	if(m_nick_name->text().size() < net::limits::min_nick_name_size) {
		setMessage(format("Nick name should have at least % characters",
						  (int)net::limits::min_nick_name_size),
				   s_error_color);
		return;
	}
	openHostSetup();
}

void MultiPlayerMenu::openHostSetup() {
	setMenuControlsVisible(false);
	// Full-window layer: CreateServer.zar then server_options.zar, centred
	// R6.3: the HOST box does not keep the password of the previous HOST
	m_host_setup = make_shared<HostSetupDialog>(FRect(float2(m_window_size)), m_window_size,
												m_nick_name->text(), string());
	m_host_setup->layout();
}

void MultiPlayerMenu::startHostedServer(const net::ServerConfig &host_config) {
	const string config_path = "mp_host.xml";
	XmlDocument doc;
	XmlNode server_node = doc.addChild("server");
	net::ServerConfig config = host_config;
	config.m_local_admin = true; // the host's own client may use /start, /kick, /password
	config.save(server_node);
	if(m_password)
		m_password->setText(config.m_password);

	if(auto res = doc.save(config_path); !res) {
		setMessage("Failed to write mp_host.xml server config", s_error_color);
		return;
	}

#ifdef _WIN32
	string cmd = format("start /B freeft.exe -server %", config_path);
	std::system(cmd.c_str());
#else
	string exe_path = "./freeft";
	char self_buf[1024];
	ssize_t self_len = readlink("/proc/self/exe", self_buf, sizeof(self_buf) - 1);
	if(self_len > 0) {
		self_buf[self_len] = '\0';
		exe_path = self_buf;
	}

	// Double-fork to spawn a detached background server without leaking zombie processes
	pid_t pid = fork();
	if(pid == 0) {
		setsid();
		pid_t gpid = fork();
		if(gpid == 0) {
			int devnull = open("/dev/null", O_RDWR);
			if(devnull >= 0) {
				dup2(devnull, STDIN_FILENO);
				dup2(devnull, STDOUT_FILENO);
				dup2(devnull, STDERR_FILENO);
				if(devnull > 2)
					close(devnull);
			}
			char *const argv[] = {const_cast<char *>(exe_path.c_str()),
								  const_cast<char *>("-server"),
								  const_cast<char *>(config_path.c_str()), nullptr};
			execv(exe_path.c_str(), argv);
			_exit(127);
		}
		_exit(0);
	} else if(pid > 0) {
		int status = 0;
		waitpid(pid, &status, 0);
	} else {
		setMessage("Failed to spawn local server process", s_error_color);
		return;
	}
#endif

	m_direct_address->setText("127.0.0.1:54321");
	m_pending_host_connect = true;
	m_host_start_time = getTime();
	setMessage("Starting local server on 127.0.0.1:54321...", ColorId::white);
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
		if(event.source == m_buttons[button_connect] && m_client && m_grid->selectedRow() == -1 &&
		   !m_direct_address->text().empty()) {
			// Retail Optional Server IP: JOIN goes there when no listed server is picked
			Address address = parseDirectAddress(m_direct_address->text());
			bool passworded = false;
			for(const auto &server : m_servers)
				if(address.isValid() && server.address == address && server.is_passworded)
					passworded = true;
			if(!address.isValid())
				setMessage("Invalid server address (use host[:port])", s_error_color);
			else if(passworded) // a listed padlocked server asks for its password here too
				openJoinPrompt(address);
			else
				connectToAddress(address);
		}
		if(event.source == m_buttons[button_connect] && m_client) {
			if(m_grid->selectedRow() != -1) {
				const auto &server = m_servers[m_grid->selectedRow()];
				// R6.3: JOIN on a padlocked server always asks "Requires Password:"
				if(server.is_passworded)
					openJoinPrompt(server.address);
				else {
					m_password->setText(string());
					connectToAddress(server.address);
				}
			}
		}
		if(event.source == m_buttons[button_host] && m_client) {
			hostLocalServer();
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
		if(event.source == m_buttons[button_squad_builder] || event.source == m_edit_char) {
			openSquadBuilder();
		}

		return true;
	}

	return false;
}

void MultiPlayerMenu::openJoinPrompt(const Address &address) {
	m_join_address = address;
	// r6_mpB_pwprompt: input_single.zar at (250,251) of the 800x600 frame
	m_join_prompt = make_shared<HudPromptDialog>(
		FRect(float2(m_window_size)), targetRect().min() + float2(250, 251),
		locale::get("multiplayerJoinTitle", "JOIN"),
		locale::get("multiplayerJoinPassword", "Requires Password:"),
		net::limits::max_password_size);
	m_join_prompt->layout();
}

void MultiPlayerMenu::openErrorBox(const string &message) {
	// r6_mpB_wrongpw: Error.zar at (199,214) of the 800x600 frame
	m_error_box = make_shared<HudErrorBox>(FRect(float2(m_window_size)),
										   targetRect().min() + float2(199, 214), message);
	m_error_box->layout();
}

void MultiPlayerMenu::connectToAddress(const Address &address, bool as_host) {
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
		rememberPlayer();
		m_last_connect_time = getTime();
		s_local_host = as_host;
		m_client->connect(address, m_nick_name->text(), m_password->text());
		m_waiting_to_connect = true;
		setMessage(format("Connecting to %...", address.toString()), ColorId::white);
	}
}

void MultiPlayerMenu::onUpdate(double time_diff) {
	HudLayer::onUpdate(time_diff);
	if(m_error_box) {
		m_error_box->update(time_diff);
		if(!m_error_box->isVisible() && !m_error_box->isShowing())
			m_error_box.reset();
	}
	if(m_join_prompt) {
		m_join_prompt->update(time_diff);
		if(!m_join_prompt->isVisible() && !m_join_prompt->isShowing()) {
			PHudPromptDialog dlg = std::move(m_join_prompt);
			if(dlg->accepted()) {
				m_password->setText(dlg->text());
				connectToAddress(m_join_address);
			}
		}
	}
	if(m_host_setup) {
		m_host_setup->update(time_diff);
		if(!m_host_setup->isVisible() && !m_host_setup->isShowing()) {
			PHostSetupDialog dlg = std::move(m_host_setup);
			setMenuControlsVisible(true);
			if(dlg->accepted())
				startHostedServer(dlg->config());
		}
	}
	if(m_mp_equip && !m_mp_equip->isOpen()) {
		if(m_squad_builder)
			m_squad_builder->onSquadEdited(m_mp_equip->activeSlot());
		m_mp_equip.reset();
	}
	if(m_squad_builder && !m_mp_equip && m_squad_builder->consumeEquipRequest())
		m_mp_equip = std::make_unique<MpEquipScreen>(m_window_size, m_squad_builder->squadForEdit(),
												m_squad_builder->activeSlot(),
												m_squad_builder->pointBudget());
	if(m_squad_builder) {
		m_squad_builder->update(time_diff);
		if(!m_squad_builder->isVisible() && !m_squad_builder->isShowing()) {
			m_squad_builder.reset();
			setMenuControlsVisible(true);
			if(m_buttons.inRange(button_squad_builder) && m_buttons[button_squad_builder]) {
				m_buttons[button_squad_builder]->setEnabled(false, false);
				m_buttons[button_squad_builder]->setHighlighted(false, false);
			}
			if(const auto *local_player = m_lobby_state.findPlayer(0);
			   local_player && !local_player->squad.empty()) {
				setMessage(format("Custom squad ready: % unit(s), % Team",
								  (int)local_player->squad.size(),
								  m_lobby_state.teamName(local_player->team)),
						   ColorId::white);
			}
		}
	}
	if(m_pending_host_connect && getTime() - m_host_start_time >= 0.35) {
		m_pending_host_connect = false;
		connectToAddress(parseDirectAddress("127.0.0.1:54321"), true);
	}
	updateLobbyData();

	m_buttons[button_connect]->setGreyed(!m_client || (m_grid->selectedRow() == -1 &&
													   m_direct_address->text().empty()));
	m_buttons[button_host]->setGreyed(!m_client || m_pending_host_connect);
	m_buttons[button_direct_connect]->setGreyed(!m_client || m_direct_address->text().empty());
	m_buttons[button_up]->setGreyed(m_grid->scrollPos() == 0);
	m_buttons[button_down]->setGreyed(m_grid->scrollPos() + m_grid->numVisibleRows() >=
									  m_grid->numRows());

	if(m_waiting_to_connect && m_client) {
		if(m_client->mode() == Client::Mode::waiting_for_world_update) {
			m_waiting_to_connect = false;
		} else if(m_client->mode() == Client::Mode::refused) {
			// R6.3: a wrong password gives "Password was not correct" with OK
			openErrorBox(game::mpRefusedText(m_client->refuseReason()));
			m_waiting_to_connect = false;
		} else if(getTime() - m_last_connect_time > 5.0) {
			openErrorBox(game::mpConnectFailedText());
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

	// R6.3: no refresh button; a server appears (and goes) by itself. FreeFT asks the lobby and
	// the LAN again every mp_server_probe_time and drops servers that stopped answering.
	if(m_last_refresh_time >= 0.0 && getTime() - m_last_refresh_time > game::mp_server_probe_time)
		m_please_refresh = true;
	if(!m_servers.empty()) {
		double now = getTime();
		int sel = m_grid->selectedRow();
		Address sel_address = m_servers.inRange(sel) ? m_servers[sel].address : Address();
		int count = (int)m_servers.size();
		m_servers.erase(std::remove_if(m_servers.begin(), m_servers.end(),
									   [&](const ServerInfo &info) {
										   return game::mpServerExpired(info.last_seen, now);
									   }),
						m_servers.end());
		if((int)m_servers.size() != count) {
			updateGrid();
			for(int n = 0; n < (int)m_servers.size(); n++)
				if(sel_address.isValid() && m_servers[n].address == sel_address)
					m_grid->selectRow(n);
		}
	}
	if(m_please_refresh && getTime() - m_last_refresh_time > 1.0) {
		m_client->requestLobbyData();
		m_client->sendLanProbe();
		m_last_refresh_time = getTime();
		m_please_refresh = false;
		m_waiting_for_refresh = true;
	}

	m_client->beginFrame();
	m_client->finishFrame();

	auto isSameServer = [](const ServerStatusChunk &a, const ServerStatusChunk &b) {
		if(a.address == b.address)
			return true;
		if(!a.server_name.empty() && a.server_name == b.server_name && a.address.port != 0 &&
		   a.address.port == b.address.port)
			return true;
		return false;
	};

	auto mergeServers = [&](const vector<pair<ServerStatusChunk, int>> &incoming, bool clear_old) {
		int index = m_grid->selectedRow();
		Address sel_address = m_servers.inRange(index) ? m_servers[index].address : Address();

		if(clear_old) {
			vector<ServerInfo> old_servers = std::move(m_servers);
			m_servers.clear();
			for(const auto &entry : incoming) {
				bool duplicate = false;
				for(auto &existing : m_servers) {
					if(isSameServer(existing, entry.first)) {
						if(entry.second > 0 && (existing.ping <= 0 || entry.second < existing.ping))
							existing.ping = entry.second;
						duplicate = true;
						break;
					}
				}
				if(duplicate)
					continue;

				ServerInfo new_info;
				((net::ServerStatusChunk &)new_info) = entry.first;
				new_info.ping = entry.second;
				if(new_info.ping <= 0) {
					for(const auto &old : old_servers) {
						if(isSameServer(old, new_info) && old.ping > 0) {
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
					if(isSameServer(existing, entry.first)) {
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

		double now = getTime();
		for(auto &existing : m_servers)
			for(const auto &entry : incoming)
				if(isSameServer(existing, entry.first))
					existing.last_seen = now;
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
		m_grid->setRowExtra(n, game::mpServerTypeLine(m_servers[n].map_name),
							m_servers[n].is_passworded);
	}
}

void MultiPlayerMenu::onDraw(Canvas2D &out) const {
	FRect back_quad((float2)m_window_size);
	out.setMaterial({ColorId::white, SimpleBlendingMode::normal});
	out.addFilledRect(back_quad, mulAlpha(ColorId::black, m_visible_time));
	out.setMaterial({});

	// Retail r4_mp1: back/Multi at native size, the title on its plate, the labels on theirs
	float2 o = rect().min();
	io::retail_ui::drawGui(out, "back/Multi", FRect(o, o + float2(800, 600)));
	auto &title_font = res::getFont("transformers_30");
	auto &label_font = res::getFont("transformers_20");
	auto label = [&](float x, float y, const char *key, const char *def) {
		res::drawText(label_font, out, float2(o.x + x, o.y + y), {s_label_col, ColorId::black},
						locale::get(key, def));
	};
	res::drawText(title_font, out, FRect(o.x, o.y + 12, o.x + 800, o.y + 40),
					{s_label_col, ColorId::black, HAlign::center, VAlign::center},
					locale::get("multiplayerTitle", "NETWORK CONFIGURATION"));
	label(47, 68, "multiplayerEnterName", "Enter Name:");
	label(399, 61, "multiplayerServerList", "Active Servers:");
	label(389, 381, "multiplayerOptionalIP", "Optional Server IP:");

	// Only errors are shown (in the list CRT); retail has no status line for scans / progress
	if(!m_squad_builder && !m_host_setup && !m_join_prompt && !m_error_box && !m_message.empty() &&
	   m_message_color == s_error_color) {
		double msg_time = getTime() - m_message_time;
		if(msg_time < 5.0) {
			float alpha = (float)min(1.0, 5.0 - msg_time);
			res::getFont("liberation_16")
				.draw(out, FRect(o.x + 401, o.y + 330, o.x + 770, o.y + 342),
					  {(IColor)mulAlpha(m_message_color, alpha), ColorId::black, HAlign::left,
					   VAlign::center},
					  m_message);
		}
	}

	if(m_squad_builder)
		m_squad_builder->draw(out);
	if(m_mp_equip)
		m_mp_equip->draw(out);
	if(m_host_setup)
		m_host_setup->draw(out);
}

void MultiPlayerMenu::drawPopups(Canvas2D &out) const {
	if(m_join_prompt)
		m_join_prompt->draw(out);
	if(m_error_box)
		m_error_box->draw(out);
}

const string MultiPlayerMenu::cellText(int server_id, int col_id) const {
	DASSERT(server_id >= 0 && server_id < (int)m_servers.size());
	const auto &row = m_servers[server_id];

	// Retail list columns: Name, Players
	if(col_id == 0)
		return row.server_name;
	else if(col_id == 1)
		return format("%/%", row.num_players, row.max_players);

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
