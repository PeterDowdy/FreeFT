// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "net/server.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <list>
#include <memory.h>

#ifdef _WIN32
typedef int socklen_t;
#include <winsock2.h>
#else
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#include "game/actor.h"
#include "game/death_match.h"
#include "game/game_mode.h"
#include "game/world.h"
#include "navi_map.h"

using namespace game;
using namespace net;

namespace net {

static bool isValidGameModeName(const string &mode) {
	return mode == "auto" || mode == "deathmatch" || mode == "team_deathmatch" ||
		   mode == "skirmish" || mode == "ctf" || mode == "assault" || mode == "scavenger";
}

static u64 hashEntityBytes(CSpan<char> data) {
	u64 h = 14695981039346656037ull;
	for(char c : data) {
		h ^= (u8)c;
		h *= 1099511628211ull;
	}
	return h;
}

static string trimBanLine(string s) {
	while(!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t'))
		s.pop_back();
	size_t start = 0;
	while(start < s.size() && (s[start] == ' ' || s[start] == '\t'))
		start++;
	return s.substr(start);
}

static string ipToString(u32 ip) {
	u8 elems[4];
	decomposeIp(ip, elems);
	char buf[32];
	snprintf(buf, sizeof(buf), "%d.%d.%d.%d", (int)elems[0], (int)elems[1], (int)elems[2],
			 (int)elems[3]);
	return string(buf);
}

ServerConfig::ServerConfig() : m_console_mode(false), m_port(0), m_max_players(16) {}

string ServerConfig::resolvedGameMode() const {
	if(m_game_mode_name != "auto")
		return m_game_mode_name;
	if(const auto *info = game::findMpMap(m_map_name))
		return game::mpModeForGameType(info->type);
	return "deathmatch";
}

ServerConfig::ServerConfig(const CXmlNode &node) : ServerConfig() {
	if(auto attrib = node.tryAttrib("max_players"))
		m_max_players = clamp(fromString<int>(attrib), 2, 32);
	if(auto attrib = node.tryAttrib("console_mode"))
		m_console_mode = fromString<bool>(attrib);
	if(auto attrib = node.tryAttrib("port"))
		m_port = clamp(fromString<int>(attrib), 0, 65535);
	if(auto attrib = node.tryAttrib("password"))
		m_password = attrib;
	if(auto attrib = node.tryAttrib("mode")) {
		string mode(attrib);
		m_game_mode_name = isValidGameModeName(mode) ? mode : "auto";
	}
	if(auto attrib = node.tryAttrib("squad_size"))
		m_squad_size = clamp(fromString<int>(attrib), 1, 6);
	if(auto attrib = node.tryAttrib("time_limit")) // 0 = until all enemy squads are defeated
		m_time_limit = clamp(fromString<float>(attrib), 0.0f, 7200.0f);
	if(auto attrib = node.tryAttrib("score_limit"))
		m_score_limit = clamp(fromString<int>(attrib), 0, 1000);
	if(auto attrib = node.tryAttrib("turn_based"))
		// mp30: 0 / 1 / 2 (game.turnBasedMulti); "true" / "false" from older configs = 2 / 0
		m_turn_based = string(attrib) == "true" ? 2 :
					   string(attrib) == "false" ? 0 : clamp(fromString<int>(attrib), 0, 2);
	if(auto attrib = node.tryAttrib("point_budget"))
		m_point_budget = clamp(fromString<int>(attrib), 500, 100000);
	if(auto attrib = node.tryAttrib("local_admin"))
		m_local_admin = fromString<bool>(attrib);
	m_options.load(node);
	if(auto attrib = node.tryAttrib("map_name"))
		m_map_name = attrib;
	if(auto attrib = node.tryAttrib("name"))
		m_server_name = attrib;
	if(m_server_name.empty())
		m_server_name = "FreeFT Server";
	if(m_server_name.size() < 4)
		m_server_name.append(4 - m_server_name.size(), '_');
	else if(m_server_name.size() > 20)
		m_server_name.resize(20);
}

game::MpGameSetup ServerConfig::gameSetup() const {
	game::MpGameSetup out;
	out.map_name = m_map_name;
	out.game_mode = m_game_mode_name;
	out.server_name = m_server_name;
	out.password = m_password;
	out.max_players = m_max_players;
	out.squad_size = m_squad_size;
	out.time_limit = m_time_limit;
	out.score_limit = m_score_limit;
	out.turn_based = m_turn_based;
	out.point_budget = m_point_budget;
	out.options = m_options;
	return out;
}

void ServerConfig::applyGameSetup(const game::MpGameSetup &setup) {
	if(!setup.map_name.empty())
		m_map_name = setup.map_name;
	m_game_mode_name = isValidGameModeName(setup.game_mode) ? setup.game_mode : "auto";
	m_server_name = setup.server_name;
	m_password = setup.password;
	m_max_players = clamp(setup.max_players, 2, 32);
	m_squad_size = setup.squad_size;
	m_time_limit = setup.time_limit;
	m_score_limit = setup.score_limit;
	m_turn_based = setup.turn_based;
	m_point_budget = setup.point_budget;
	m_options = setup.options;
}

bool ServerConfig::isValid() const { return !m_server_name.empty() && !m_map_name.empty(); }

void ServerConfig::save(XmlNode &node) {
	node.addAttrib("name", node.own(m_server_name));
	node.addAttrib("map_name", node.own(m_map_name));
	node.addAttrib("port", m_port);
	node.addAttrib("max_players", m_max_players);
	node.addAttrib("console_mode", m_console_mode);
	node.addAttrib("password", node.own(m_password));
	node.addAttrib("mode", node.own(m_game_mode_name));
	node.addAttrib("squad_size", m_squad_size);
	node.addAttrib("time_limit", m_time_limit);
	node.addAttrib("score_limit", m_score_limit);
	node.addAttrib("turn_based", m_turn_based);
	node.addAttrib("point_budget", m_point_budget);
	node.addAttrib("local_admin", m_local_admin);
	m_options.save(node);
}

Server::Server(const ServerConfig &config)
	: LocalHost(Address(config.m_port)), m_config(config), m_game_mode(nullptr) {
	if(!isValidGameModeName(m_config.m_game_mode_name))
		m_config.m_game_mode_name = "auto";
	m_config.m_squad_size = clamp(m_config.m_squad_size, 1, 6);
	m_config.m_max_players = clamp(m_config.m_max_players, 1, (int)max_remote_hosts);
	m_config.m_point_budget = clamp(m_config.m_point_budget, 500, 100000);
	m_lobby_timeout = m_current_time = getTime();
	loadBans();
	initLanDiscovery();
	printf("Creating server: %s (map: %s, mode: %s, squad: %d, turn_based: %s, budget: %d)\n",
		   m_config.m_server_name.c_str(), m_config.m_map_name.c_str(),
		   m_config.resolvedGameMode().c_str(), m_config.m_squad_size,
		   m_config.m_turn_based == 1 ? "individual" : m_config.m_turn_based ? "squad" : "off",
		   m_config.m_point_budget);
}

Server::~Server() {
	closeLanDiscovery();
	for(int n = 0; n < (int)m_clients.size(); n++) {
		const ClientInfo &client = m_clients[n];
		if(!client.isValid() || client.host_id >= numRemoteHosts())
			continue;
		if(RemoteHost *host = getRemoteHost(client.host_id)) {
			beginSending(client.host_id);
			host->enqueUChunk({}, ChunkType::leave, 0, 0);
			finishSending();
		}
	}

	//TODO: proper error handling
	OutPacket out({0, -1, -1, PacketFlag::lobby});
	out << LobbyChunkId::server_down;
	sendLobbyPacket(out.data());
}

int Server::numActiveClients() const {
	int out = 0;
	for(int n = 0; n < (int)m_clients.size(); n++) {
		const ClientInfo &c = m_clients[n];
		if(c.isValid() &&
		   (c.mode == ClientMode::connected ||
			(c.mode == ClientMode::connecting && c.is_loading_level)))
			out++;
	}
	return out;
}

void Server::disconnectClient(int client_id) {
	DASSERT(client_id >= 0 && client_id < (int)m_clients.size());
	m_clients[client_id].mode = ClientMode::to_be_removed;
	m_clients[client_id].notify_others = true;
	m_clients[client_id].nick_name = string();
}

bool Server::isIpBanned(u32 ip) const {
	string ip_str = ipToString(ip);
	return std::find(m_banned_ips.begin(), m_banned_ips.end(), ip_str) != m_banned_ips.end();
}

bool Server::kickClient(int client_id, const string &reason) {
	if(client_id < 0 || client_id >= (int)m_clients.size())
		return false;
	ClientInfo &client = m_clients[client_id];
	if(!client.isValid() || client.mode == ClientMode::to_be_removed)
		return false;
	if(client.host_id >= 0 && client.host_id < numRemoteHosts()) {
		if(RemoteHost *host = getRemoteHost(client.host_id)) {
			beginSending(client.host_id);
			host->enqueUChunk({}, ChunkType::leave, 0, 0);
			finishSending();
		}
	}
	printf("Kicked client %d (%s): %s\n", client_id, client.nick_name.c_str(),
		   reason.empty() ? "Kicked by admin" : reason.c_str());
	disconnectClient(client_id);
	return true;
}

bool Server::isLocalAdmin(int client_id) const {
	if(!m_config.m_local_admin || client_id < 0 || client_id >= (int)m_clients.size())
		return false;
	const ClientInfo &client = m_clients[client_id];
	if(!client.isValid() || client.host_id < 0 || client.host_id >= numRemoteHosts())
		return false;
	const RemoteHost *host = getRemoteHost(client.host_id);
	return host && host->address().ip == ((127u << 24) | 1u);
}

bool Server::banClient(int client_id, const string &reason) {
	if(client_id < 0 || client_id >= (int)m_clients.size())
		return false;
	ClientInfo &client = m_clients[client_id];
	if(!client.isValid() || client.mode == ClientMode::to_be_removed)
		return false;
	if(client.host_id >= 0 && client.host_id < numRemoteHosts()) {
		if(RemoteHost *host = getRemoteHost(client.host_id)) {
			string ip_str = ipToString(host->address().ip);
			if(std::find(m_banned_ips.begin(), m_banned_ips.end(), ip_str) == m_banned_ips.end()) {
				m_banned_ips.push_back(ip_str);
				saveBans();
			}
			printf("Banned IP %s (client %d)\n", ip_str.c_str(), client_id);
		}
	}
	return kickClient(client_id, reason.empty() ? "Banned by admin" : reason);
}

bool Server::unbanIp(const string &ip) {
	string target = trimBanLine(ip);
	if(target.empty())
		return false;
	auto it = std::find(m_banned_ips.begin(), m_banned_ips.end(), target);
	if(it == m_banned_ips.end())
		return false;
	m_banned_ips.erase(it);
	saveBans();
	printf("Unbanned IP %s\n", target.c_str());
	return true;
}

void Server::loadBans() {
	m_banned_ips.clear();
	std::ifstream in("data/bans.txt");
	if(!in.is_open())
		return;
	string line;
	while(std::getline(in, line)) {
		string trimmed = trimBanLine(line);
		if(trimmed.empty() || trimmed[0] == '#')
			continue;
		if(std::find(m_banned_ips.begin(), m_banned_ips.end(), trimmed) == m_banned_ips.end())
			m_banned_ips.push_back(std::move(trimmed));
	}
}

void Server::saveBans() const {
	std::error_code ec;
	std::filesystem::create_directories("data", ec);
	std::ofstream out("data/bans.txt", std::ios::trunc);
	if(!out.is_open())
		return;
	for(const string &ip : m_banned_ips) {
		if(!ip.empty())
			out << ip << "\n";
	}
}

int Server::clientPingMs(int client_id) const {
	if(client_id < 0 || client_id >= (int)m_clients.size() || !m_clients[client_id].isValid())
		return 0;
	return m_clients[client_id].ping_ms;
}

int Server::pingMs() const {
	int sum = 0, count = 0;
	for(const auto &c : m_clients) {
		if(c.isValid() && c.mode == ClientMode::connected) {
			sum += c.ping_ms;
			count++;
		}
	}
	return count > 0 ? sum / count : 0;
}

void Server::initLanDiscovery() {
	if(m_lan_fd >= 0)
		return;
	int fd = (int)socket(AF_INET, SOCK_DGRAM, 0);
	if(fd < 0)
		return;

	int opt = 1;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));
#ifdef SO_REUSEPORT
	setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, (const char *)&opt, sizeof(opt));
#endif
	setsockopt(fd, SOL_SOCKET, SO_BROADCAST, (const char *)&opt, sizeof(opt));

	sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_ANY);
	addr.sin_port = htons(lan_discovery_port);

	if(bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
#ifdef _WIN32
		closesocket(fd);
#else
		::close(fd);
#endif
		return;
	}

#ifdef _WIN32
	unsigned long int non_blocking = 1;
	ioctlsocket(fd, FIONBIO, &non_blocking);
#else
	fcntl(fd, F_SETFL, O_NONBLOCK);
#endif
	m_lan_fd = fd;
}

void Server::closeLanDiscovery() {
	if(m_lan_fd >= 0) {
#ifdef _WIN32
		closesocket(m_lan_fd);
#else
		::close(m_lan_fd);
#endif
		m_lan_fd = -1;
	}
}

void Server::pollLanDiscovery() {
	if(m_lan_fd < 0 || !m_game_mode)
		return;

	char buf[256];
	for(int iter = 0; iter < 16; iter++) {
		sockaddr_in src;
		socklen_t src_len = sizeof(src);
		int len = (int)recvfrom(m_lan_fd, buf, sizeof(buf), 0, (struct sockaddr *)&src, &src_len);
		if(len < 13)
			break;
		if(memcmp(buf, "FFTLQ", 5) != 0)
			continue;

		double probe_ts = 0.0;
		memcpy(&probe_ts, buf + 5, sizeof(double));

		auto payload = memorySaver(limits::packet_size);
		payload.saveData(cspan("FFTLR", 5));
		u16 game_port = m_socket.boundPort();
		if(game_port == 0)
			game_port = (u16)(m_config.m_port > 0 ? m_config.m_port : 27150);
		payload.pack(probe_ts, game_port);

		ServerStatusChunk status;
		status.address = Address(0, game_port);
		status.map_name = m_config.m_map_name;
		status.server_name = m_config.m_server_name;
		status.num_players = numActiveClients();
		status.max_players = maxPlayers();
		status.is_passworded = !m_config.m_password.empty();
		status.custom_chars = m_config.m_options.custom_chars;
		status.game_mode = m_game_mode->typeId();
		status.save(payload);

		auto data = payload.data();
		sendto(m_lan_fd, data.data(), (int)data.size(), 0, (struct sockaddr *)&src, src_len);
	}
}

void Server::handleHostReceiving(RemoteHost &host, int client_id) {
	if(!m_world)
		return;
	ClientInfo &client = m_clients[client_id];

	char buffer[limits::packet_size];
	while(const Chunk *chunk_ptr = host.getIChunk()) {
		InChunk chunk(*chunk_ptr);

		if(chunk.type() == ChunkType::join && client.mode == ClientMode::connecting &&
		   !client.is_loading_level) {
			chunk >> client.nick_name;
			string password;
			chunk >> password;

			bool disconnect = false;
			RefuseReason refuse_reason;

			if(isIpBanned(host.address().ip)) {
				refuse_reason = RefuseReason::banned;
				disconnect = true;
			} else if(!m_config.m_password.empty() && password != m_config.m_password) {
				refuse_reason = RefuseReason::wrong_password;
				disconnect = true;
			} else if(numActiveClients() >= maxPlayers()) {
				refuse_reason = RefuseReason::server_full;
				disconnect = true;
			} else
				for(int n = 0; n < (int)m_clients.size(); n++)
					if(n != client_id && m_clients[n].isValid() &&
					   m_clients[n].mode != ClientMode::to_be_removed &&
					   m_clients[n].nick_name == client.nick_name) {
						refuse_reason = RefuseReason::nick_already_used;
						disconnect = true;
						break;
					}

			if(disconnect) {
				auto temp = memorySaver();
				temp << refuse_reason;
				host.enqueChunk(temp.data(), ChunkType::join_refuse, 0);
				disconnectClient(client_id);
				break;
			}

			client.is_loading_level = true;
			client.update_map.resize(m_world->entityCount() * 2);
			client.entity_hashes.assign(m_world->entityCount() * 2, 0);
			client.entity_hash_valid.assign(m_world->entityCount() * 2, 0);
			for(int n = 0; n < m_world->entityCount(); n++)
				if(m_world->refEntity(n))
					client.update_map[n] = true;

			auto temp = memorySaver();
			encodeInt(temp, client_id);
			LevelInfoChunk{m_world->mapName(), m_world->gameModeId(), m_world->levelChecksum()}.save(temp);
			host.enqueChunk(temp.data(), ChunkType::join_accept, 0);

			printf("Client connected (%d / %d): %s (%s)\n", numActiveClients(), maxPlayers(),
				   client.nick_name.c_str(), host.address().toString().c_str());
		} else if(chunk.type() == ChunkType::level_loaded &&
				  client.mode == ClientMode::connecting) {
			//TODO: timeout for level_loaded?
			client.mode = ClientMode::connected;
			client.is_loading_level = false;
			client.notify_others = true;
			host.verify(true);

			if(m_game_mode)
				m_game_mode->onClientConnected(client_id, client.nick_name);
			break;
		} else if(chunk.type() == ChunkType::leave) {
			disconnectClient(client_id);
			break;
		} else if(chunk.type() == ChunkType::ping) {
			if(!chunk.atEnd()) {
				u8 is_pong = 0;
				double sent_time = 0.0;
				chunk.unpack(is_pong, sent_time);
				if(is_pong == 0) {
					auto temp = memorySaver();
					u8 pong = 1;
					temp.pack(pong, sent_time);
					host.enqueChunk(temp.data(), ChunkType::ping, 0);
				} else if(is_pong == 1) {
					int rtt = clamp((int)((getTime() - sent_time) * 1000.0), 0, 9999);
					client.ping_ms = client.ping_ms == 0 ? rtt : (client.ping_ms * 3 + rtt) / 4;
				}
			}
		} else if(chunk.type() == ChunkType::message && client.mode == ClientMode::connected) {
			m_world->onMessage(chunk, client_id);
		}
	}
}

bool Server::isEntityRelevant(int client_id, const Entity &entity) const {
	// Always replicate critical gameplay entities (actors, triggers, doors, turrets, projectiles, impacts).
	EntityId type = entity.typeId();
	if(type != EntityId::item && type != EntityId::container)
		return true;
	if(!m_game_mode)
		return true;
	const GameClient *gc = m_game_mode->client(client_id);
	if(!gc || gc->pcs.empty())
		return true;

	constexpr float kRelevancyRadiusSq = 180.0f * 180.0f;
	bool any_pc_alive = false;
	for(const auto &pc : gc->pcs) {
		const Actor *actor = m_world->refEntity<Actor>(pc.entityRef());
		if(!actor)
			continue;
		any_pc_alive = true;
		if(distanceSq(actor->pos().xz(), entity.pos().xz()) <= kRelevancyRadiusSq)
			return true;
	}
	return !any_pc_alive;
}

void Server::handleHostSending(RemoteHost &host, int client_id) {
	if(!m_world)
		return;
	ClientInfo &client = m_clients[client_id];
	beginSending(client.host_id);

	if(client.mode == ClientMode::connected) {
		if(m_current_time - client.last_ping_sent >= 2.0) {
			auto ping_data = memorySaver();
			u8 is_pong = 0;
			ping_data.pack(is_pong, m_current_time);
			host.enqueChunk(ping_data.data(), ChunkType::ping, 0);
			client.last_ping_sent = m_current_time;
		}
		int needed = max(m_world->entityCount(), client.update_map.size());
		if((int)client.entity_hashes.size() < needed) {
			client.entity_hashes.resize(needed, 0);
			client.entity_hash_valid.resize(needed, 0);
		}
		for(int n = 0; n < (int)m_replication_list.size(); n++)
			client.update_map[m_replication_list[n]] = true;
		vector<int> &lost = host.lostUChunks();
		for(int n = 0; n < (int)lost.size(); n++) {
			int id = lost[n];
			client.update_map[id] = true;
			if(id >= 0 && id < (int)client.entity_hash_valid.size())
				client.entity_hash_valid[id] = 0;
		}
		lost.clear();

		//TODO: apply priorities to entities
		//TODO: priority for objects visible by client

		int idx = 0;
		BitVector &map = client.update_map;
		char buffer[limits::packet_size];

		while(idx < m_world->entityCount()) {
			if(!map.any(idx >> BitVector::base_shift)) {
				idx = ((idx >> BitVector::base_shift) + 1) << BitVector::base_shift;
				continue;
			}

			if(map[idx]) {
				const Entity *entity = m_world->refEntity(idx);

				if(entity && !isEntityRelevant(client_id, *entity)) {
					idx++;
					continue;
				}

				auto temp = memorySaver();
				u64 entity_hash = 0;
				if(entity) {
					temp << entity->typeId();
					entity->save(temp);
					entity_hash = hashEntityBytes(temp.data());
					if(client.entity_hash_valid[idx] && client.entity_hashes[idx] == entity_hash) {
						map[idx] = false;
						m_delta_skipped_updates++;
						idx++;
						continue;
					}
				}
				if(host.enqueUChunk(temp.data(),
									entity ? ChunkType::entity_full : ChunkType::entity_delete, idx,
									1)) {
					map[idx] = false;
					if(entity) {
						client.entity_hashes[idx] = entity_hash;
						client.entity_hash_valid[idx] = 1;
					} else {
						client.entity_hash_valid[idx] = 0;
					}
				} else
					break;
			}

			idx++;
		}
	}

	finishSending();
}

void Server::beginFrame() {
	if(!m_world)
		return;

	InPacket packet;
	Address source;

	double time = getTime();
	m_current_time = time;
	if(m_reload_pending)
		reloadLevel();

	LocalHost::receive();
	pollLanDiscovery();

	while(getLobbyPacket(packet)) {
		if(packet.pos() == 0)
			packet.seek(PacketInfo::header_size);
		LobbyChunkId id;
		packet >> id;
		Address target;
		packet >> target.ip >> target.port;

		if(id == LobbyChunkId::join_request && target.isValid()) {
			OutPacket punch({0, -1, -1, PacketFlag::lobby});
			punch << LobbyChunkId::punch_through;
			m_socket.send(punch.data(), target);
		}
	}

	for(int h = 0; h < numRemoteHosts(); h++) {
		RemoteHost *host = getRemoteHost(h);

		if(!host)
			continue;

		if((int)m_clients.size() <= h)
			m_clients.resize(h + 1);
		ClientInfo &client = m_clients[h];
		if(!client.isValid()) {
			client = ClientInfo();
			client.mode = ClientMode::connecting;
			client.host_id = h;
		}
		if(m_world->entityCount() > client.update_map.size())
			client.update_map.resize(m_world->entityCount() * 2);

		handleHostReceiving(*host, h);
	}
}

void Server::finishFrame() {
	if(!m_world)
		return;
	m_timestamp++;

	if(m_game_mode) {
		for(int h = 0; h < (int)m_clients.size(); h++)
			if(m_clients[h].mode == ClientMode::to_be_removed)
				m_game_mode->onClientDisconnected(h);
	}

	for(int h = 0; h < numRemoteHosts(); h++) {
		RemoteHost *host = getRemoteHost(h);

		if(!host || h >= (int)m_clients.size())
			continue;

		ClientInfo &client = m_clients[h];
		if(m_world->entityCount() > client.update_map.size())
			client.update_map.resize(m_world->entityCount() * 2);

		handleHostSending(*host, h);

		if(host->timeout() > 10.0) {
			printf("Disconnecting host (timeout)\n");
			disconnectClient(h);
		}
	}

	for(int h = 0; h < (int)m_clients.size(); h++) {
		ClientInfo &client = m_clients[h];
		if(client.mode == ClientMode::to_be_removed) {
			if(h < numRemoteHosts()) {
				if(RemoteHost *host = getRemoteHost(h))
					printf("Client disconnected: %s\n", host->address().toString().c_str());
				removeRemoteHost(h);
			}
			client.mode = ClientMode::invalid;
			client.host_id = -1;
		}
	}

	m_replication_list.clear();

	if(m_current_time >= m_lobby_timeout && m_game_mode) {
		OutPacket out({0, -1, -1, PacketFlag::lobby});
		ServerStatusChunk chunk;
		chunk.address = Address();
		//TODO: send map title, which should be shorter
		chunk.map_name = m_config.m_map_name;
		chunk.server_name = m_config.m_server_name;
		chunk.num_players = numActiveClients();
		chunk.max_players = maxPlayers();
		chunk.is_passworded = !m_config.m_password.empty();
		chunk.custom_chars = m_config.m_options.custom_chars;
		chunk.game_mode = m_game_mode->typeId();
		out << LobbyChunkId::server_status;
		chunk.save(out);
		sendLobbyPacket(out.data());
		m_lobby_timeout = m_current_time + 10.0;
	}
}

void Server::setWorld(PWorld world) {
	DASSERT(world);
	if(!world)
		return;

	m_config.m_map_name = world->mapName();
	world->assignGameMode<DeathMatchServer>(
		m_config.resolvedGameMode(), m_config.m_squad_size, (double)m_config.m_time_limit,
		m_config.m_score_limit, m_config.m_options.friendly_fire > 0, m_config.m_turn_based,
		m_config.m_point_budget);
	if(auto *dms = dynamic_cast<DeathMatchServer *>(world->gameMode()))
		dms->setOptions(m_config.m_options);
	setPacketsPerFrame(m_config.m_options.bandwidth);

	//TODO send level_info to clients
	m_world = world;
	m_world->setReplicator(this);
	m_game_mode = dynamic_cast<GameModeServer *>(m_world->gameMode());
	if(auto *dm = dynamic_cast<DeathMatchServer *>(m_game_mode)) {
		dm->setAdminCallback([this](int client_id, bool ban, const string &reason) {
			return ban ? banClient(client_id, reason) : kickClient(client_id, reason);
		});
		dm->setUnbanCallback([this](const string &ip) { return unbanIp(ip); });
		dm->setIsAdminCallback([this](int client_id) { return isLocalAdmin(client_id); });
		dm->setPasswordCallback([this](const string &pass) {
			m_config.m_password = pass;
			printf("Server password %s\n", pass.empty() ? "removed" : "changed");
		});
		// Retail game_setup (hosted games): the host's Mission / Options / Host settings and
		// Start Game, which reloads the mission
		dm->setGameSetup(m_config.gameSetup(), m_config.m_local_admin);
		dm->setSetupCallback([this](const game::MpGameSetup &setup) {
			m_config.applyGameSetup(setup);
			setPacketsPerFrame(m_config.m_options.bandwidth);
			printf("Game setup changed: %s (%s)\n", m_config.m_map_name.c_str(),
				   m_config.resolvedGameMode().c_str());
		});
		dm->setStartCallback([this]() { requestLevelReload(); });
	}

	m_config.m_map_name = m_world ? m_world->mapName() : "";
}

void Server::reloadLevel() {
	m_reload_pending = false;
	if(!m_world)
		return;
	// Only the retail MP missions (data/mp_maps.xml) or the current map can be chosen
	if(m_config.m_map_name != m_world->mapName() && !game::findMpMap(m_config.m_map_name)) {
		printf("Error: Map '%s' is not a multiplayer mission\n", m_config.m_map_name.c_str());
		m_config.m_map_name = m_world->mapName();
	}
	DeathMatchServer::Carry carry;
	if(auto *old_dm = dynamic_cast<DeathMatchServer *>(m_game_mode))
		carry = old_dm->exportCarry();
	PWorld old_world = m_world;
	old_world->setReplicator(nullptr);
	m_game_mode = nullptr;
	PWorld world(new World(m_config.m_map_name, World::Mode::server));
	setWorld(world);
	if(auto *dm = dynamic_cast<DeathMatchServer *>(m_game_mode))
		dm->importCarry(std::move(carry));
	m_replication_list.clear();
	m_level_reloads++;

	auto temp = memorySaver();
	LevelInfoChunk{m_world->mapName(), m_world->gameModeId(), m_world->levelChecksum()}.save(temp);
	for(int n = 0; n < (int)m_clients.size(); n++) {
		ClientInfo &client = m_clients[n];
		bool joined = client.mode == ClientMode::connected ||
					  (client.mode == ClientMode::connecting && client.is_loading_level);
		if(!client.isValid() || !joined || client.host_id >= numRemoteHosts())
			continue;
		RemoteHost *host = getRemoteHost(client.host_id);
		if(!host)
			continue;
		// The client reloads the map and answers level_loaded, as after join_accept
		client.mode = ClientMode::connecting;
		client.is_loading_level = true;
		client.update_map.resize(m_world->entityCount() * 2);
		client.update_map.fill(false);
		client.entity_hashes.assign(m_world->entityCount() * 2, 0);
		client.entity_hash_valid.assign(m_world->entityCount() * 2, 0);
		for(int e = 0; e < m_world->entityCount(); e++)
			if(m_world->refEntity(e))
				client.update_map[e] = true;
		// Channel 1: after the old world's messages
		host->enqueChunk(temp.data(), ChunkType::level_info, 1);
	}
	printf("Level reloaded: %s (%s)\n", m_config.m_map_name.c_str(),
		   m_config.resolvedGameMode().c_str());
}

void Server::replicateEntity(int entity_id) { m_replication_list.emplace_back(entity_id); }

void Server::sendMessage(CSpan<char> data, int target_id) {
	for(int c = 0; c < (int)m_clients.size(); c++) {
		const ClientInfo &client = m_clients[c];
		if(client.isValid() && client.mode == ClientMode::connected && !client.is_loading_level &&
		   (target_id == -1 || c == target_id) && client.host_id < numRemoteHosts()) {
			RemoteHost *host = getRemoteHost(client.host_id);
			if(host)
				host->enqueChunk(data, ChunkType::message, 1);
		}
	}
}

}
