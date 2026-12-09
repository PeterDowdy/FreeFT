// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.

#include "net/server.h"

#include <algorithm>
#include <cstdio>
#include <list>
#include <memory.h>

#include "game/death_match.h"
#include "game/game_mode.h"
#include "game/world.h"
#include "navi_map.h"

using namespace game;
using namespace net;

namespace net {

static bool isValidGameModeName(const string &mode) {
	return mode == "deathmatch" || mode == "team_deathmatch" || mode == "skirmish" ||
		   mode == "ctf" || mode == "assault" || mode == "scavenger";
}

ServerConfig::ServerConfig()
	: m_console_mode(false), m_game_mode_name("deathmatch"), m_port(0), m_max_players(16),
	  m_squad_size(1), m_time_limit(600.0f), m_score_limit(0), m_friendly_fire(false) {}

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
		m_game_mode_name = isValidGameModeName(mode) ? mode : "deathmatch";
	}
	if(auto attrib = node.tryAttrib("squad_size"))
		m_squad_size = clamp(fromString<int>(attrib), 1, 4);
	if(auto attrib = node.tryAttrib("time_limit"))
		m_time_limit = clamp(fromString<float>(attrib), 60.0f, 7200.0f);
	if(auto attrib = node.tryAttrib("score_limit"))
		m_score_limit = clamp(fromString<int>(attrib), 0, 1000);
	if(auto attrib = node.tryAttrib("friendly_fire"))
		m_friendly_fire = fromString<bool>(attrib);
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
	node.addAttrib("friendly_fire", m_friendly_fire);
}

Server::Server(const ServerConfig &config)
	: LocalHost(Address(config.m_port)), m_config(config), m_game_mode(nullptr) {
	if(!isValidGameModeName(m_config.m_game_mode_name))
		m_config.m_game_mode_name = "deathmatch";
	m_config.m_squad_size = clamp(m_config.m_squad_size, 1, 4);
	m_config.m_max_players = clamp(m_config.m_max_players, 1, (int)max_remote_hosts);
	m_lobby_timeout = m_current_time = getTime();
	printf("Creating server: %s (map: %s, mode: %s, squad: %d)\n", m_config.m_server_name.c_str(),
		   m_config.m_map_name.c_str(), m_config.m_game_mode_name.c_str(), m_config.m_squad_size);
}

Server::~Server() {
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

			if(!m_config.m_password.empty() && password != m_config.m_password) {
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
			for(int n = 0; n < m_world->entityCount(); n++)
				if(m_world->refEntity(n))
					client.update_map[n] = true;

			auto temp = memorySaver();
			encodeInt(temp, client_id);
			LevelInfoChunk{m_world->mapName(), m_world->gameModeId()}.save(temp);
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
		} else if(chunk.type() == ChunkType::message && client.mode == ClientMode::connected) {
			m_world->onMessage(chunk, client_id);
		}
	}
}

void Server::handleHostSending(RemoteHost &host, int client_id) {
	if(!m_world)
		return;
	ClientInfo &client = m_clients[client_id];
	beginSending(client.host_id);

	if(client.mode == ClientMode::connected) {
		for(int n = 0; n < (int)m_replication_list.size(); n++)
			client.update_map[m_replication_list[n]] = true;
		vector<int> &lost = host.lostUChunks();
		for(int n = 0; n < (int)lost.size(); n++)
			client.update_map[lost[n]] = true;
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

				auto temp = memorySaver();
				if(entity) {
					temp << entity->typeId();
					entity->save(temp);
				}
				if(host.enqueUChunk(temp.data(),
									entity ? ChunkType::entity_full : ChunkType::entity_delete, idx,
									1))
					map[idx] = false;
				else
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

	LocalHost::receive();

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

	world->assignGameMode<DeathMatchServer>(m_config.m_game_mode_name, m_config.m_squad_size,
											(double)m_config.m_time_limit, m_config.m_score_limit,
											m_config.m_friendly_fire);

	//TODO send level_info to clients
	m_world = world;
	m_world->setReplicator(this);
	m_game_mode = dynamic_cast<GameModeServer *>(m_world->gameMode());

	m_config.m_map_name = m_world ? m_world->mapName() : "";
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
