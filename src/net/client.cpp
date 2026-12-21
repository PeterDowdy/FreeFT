// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "net/client.h"

#include <cstdio>
#include <cstring>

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
#include "game/world.h"
#include "net/host.h"
#include "net/socket.h"

#include "game/death_match.h"

using namespace game;
using namespace net;

namespace net {

Client::Client(int port)
	: LocalHost(Address(port ? port : net::randomPort())), m_mode(Mode::disconnected),
	  m_server_id(-1), m_client_id(-1) {}

bool Client::getLobbyData(vector<ServerStatusChunk> &out) {
	InPacket packet;
	bool any_packets = false;

	while(getLobbyPacket(packet)) {
		if(packet.pos() == 0)
			packet.seek(PacketInfo::header_size);
		// TODO: verify that this is ok
		// TODO: validation in net module needs rethinking
		LobbyChunkId chunk_id;
		packet >> chunk_id;

		if(chunk_id == LobbyChunkId::server_list) {
			while(!packet.atEnd()) {
				ServerStatusChunk chunk;
				chunk.load(packet);
				if(chunk.address.isValid())
					out.push_back(chunk);
			}
		}
		any_packets = true;
	}

	return any_packets;
}

void Client::requestLobbyData() {
	OutPacket request({0, -1, -1, PacketFlag::lobby});
	request << LobbyChunkId::server_list_request;
	sendLobbyPacket(request.data());
}

bool Client::ensureLanSocket() {
	if(m_lan_fd >= 0)
		return true;
	int fd = (int)socket(AF_INET, SOCK_DGRAM, 0);
	if(fd < 0)
		return false;

	int opt = 1;
	setsockopt(fd, SOL_SOCKET, SO_BROADCAST, (const char *)&opt, sizeof(opt));

#ifdef _WIN32
	unsigned long int non_blocking = 1;
	ioctlsocket(fd, FIONBIO, &non_blocking);
#else
	fcntl(fd, F_SETFL, O_NONBLOCK);
#endif
	m_lan_fd = fd;
	return true;
}

void Client::closeLanSocket() {
	if(m_lan_fd >= 0) {
#ifdef _WIN32
		closesocket(m_lan_fd);
#else
		::close(m_lan_fd);
#endif
		m_lan_fd = -1;
	}
}

void Client::sendLanProbe() {
	if(!ensureLanSocket())
		return;

	char pkt[13];
	memcpy(pkt, "FFTLQ", 5);
	double now = getTime();
	memcpy(pkt + 5, &now, sizeof(double));

	sockaddr_in bcast;
	memset(&bcast, 0, sizeof(bcast));
	bcast.sin_family = AF_INET;
	bcast.sin_port = htons(lan_discovery_port);
	bcast.sin_addr.s_addr = htonl(INADDR_BROADCAST);
	sendto(m_lan_fd, pkt, sizeof(pkt), 0, (struct sockaddr *)&bcast, sizeof(bcast));

	sockaddr_in local;
	memset(&local, 0, sizeof(local));
	local.sin_family = AF_INET;
	local.sin_port = htons(lan_discovery_port);
	local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sendto(m_lan_fd, pkt, sizeof(pkt), 0, (struct sockaddr *)&local, sizeof(local));
}

void Client::sendDirectLanProbe(const Address &address) {
	if(!address.isValid() || !ensureLanSocket())
		return;

	char pkt[13];
	memcpy(pkt, "FFTLQ", 5);
	double now = getTime();
	memcpy(pkt + 5, &now, sizeof(double));

	sockaddr_in dst;
	memset(&dst, 0, sizeof(dst));
	dst.sin_family = AF_INET;
	dst.sin_port = htons(lan_discovery_port);
	dst.sin_addr.s_addr = htonl(address.ip);
	sendto(m_lan_fd, pkt, sizeof(pkt), 0, (struct sockaddr *)&dst, sizeof(dst));
}

bool Client::pollLanResponses(vector<pair<ServerStatusChunk, int>> &out) {
	if(m_lan_fd < 0)
		return false;

	bool any = false;
	char buf[limits::recv_packet_size];
	for(int iter = 0; iter < 32; iter++) {
		sockaddr_in src;
		socklen_t src_len = sizeof(src);
		int len = (int)recvfrom(m_lan_fd, buf, sizeof(buf), 0, (struct sockaddr *)&src, &src_len);
		if(len < 15)
			break;
		if(memcmp(buf, "FFTLR", 5) != 0)
			continue;

		PodVector<char> raw;
		raw.resize(len - 5);
		memcpy(raw.data(), buf + 5, (size_t)(len - 5));
		MemoryStream sr(std::move(raw), true);

		double sent_ts = 0.0;
		u16 game_port = 0;
		sr.unpack(sent_ts, game_port);

		ServerStatusChunk chunk;
		chunk.load(sr);
		u32 sender_ip = ntohl(src.sin_addr.s_addr);
		u16 port = game_port ? game_port : (chunk.address.port ? chunk.address.port : 27150);
		chunk.address = Address(sender_ip, port);

		int rtt_ms = clamp((int)((getTime() - sent_ts) * 1000.0), 1, 9999);
		out.emplace_back(std::move(chunk), rtt_ms);
		any = true;
	}
	return any;
}

void Client::connect(Address address, const string &nick_name, const string &password) {
	if(m_mode != Mode::disconnected)
		disconnect();

	{
		OutPacket punch_through({0, -1, -1, PacketFlag::lobby});
		punch_through << LobbyChunkId::join_request << address.ip << address.port;
		sendLobbyPacket(punch_through.data());
	}

	m_nick_name = nick_name;
	m_server_address = address;
	m_server_id = addRemoteHost(m_server_address, -1);
	if(m_server_id != -1) {
		RemoteHost *host = getRemoteHost(m_server_id);
		auto chunk = memorySaver();
		chunk << m_nick_name << password;
		host->enqueChunk(chunk.data(), ChunkType::join, 0);
		m_mode = Mode::connecting;
	}
}

void Client::disconnect() {
	if(m_server_id != -1) {
		RemoteHost *host = getRemoteHost(m_server_id);
		if(host) {
			beginSending(m_server_id);
			host->enqueUChunk({}, ChunkType::leave, 0, 0);
			finishSending();
			removeRemoteHost(m_server_id);
			m_server_id = -1;
		}

		m_server_id = -1;
		m_client_id = -1;
		m_mode = Mode::disconnected;
		m_ping_ms = 0;
		m_last_ping_sent = 0.0;
		m_remote_interp.clear();
	}
}

Client::~Client() {
	disconnect();
	closeLanSocket();
}

void Client::setWorld(game::PWorld world) {
	m_remote_interp.clear();
	if(m_mode != Mode::waiting_for_world_update) {
		m_world = world;
		return;
	}

	if(world->mapName() == m_level_info.map_name) {
		if(m_level_info.game_mode == GameModeId::death_match) {
			world->assignGameMode<DeathMatchClient>(m_client_id, m_nick_name);
		}
		world->setReplicator(this);
		// Retail out of sync (message 0xcf): this client's map differs from the server's
		if(m_level_info.level_checksum && m_level_info.level_checksum != world->levelChecksum())
			if(auto *dm = dynamic_cast<DeathMatchClient *>(world->gameMode()))
				dm->reportOutOfSync();
		m_world = world;
		m_mode = Mode::world_updated;
	}
}

void Client::beginFrame() {
	LocalHost::receive();

	if(m_server_id == -1)
		return;
	RemoteHost *host = getRemoteHost(m_server_id);
	if(!host)
		return;

	auto handleServerDisconnect = [&]() {
		printf("Disconnected by server.\n");
		removeRemoteHost(m_server_id);
		m_server_id = -1;
		m_client_id = -1;
		m_mode = Mode::disconnected;
		m_ping_ms = 0;
		m_last_ping_sent = 0.0;
	};

	if(m_mode == Mode::connecting) {
		while(const Chunk *chunk_ptr = host->getIChunk()) {
			InChunk chunk(*chunk_ptr);

			if(chunk.type() == ChunkType::join_accept) {
				host->verify(true);
				m_client_id = decodeInt(chunk);
				m_level_info.load(chunk);
				m_mode = Mode::waiting_for_world_update;
				break;
			} else if(chunk.type() == ChunkType::join_refuse) {
				chunk >> m_refuse_reason;
				removeRemoteHost(m_server_id);
				m_server_id = -1;
				m_mode = Mode::refused;
				return;
			} else if(chunk.type() == ChunkType::leave) {
				handleServerDisconnect();
				return;
			}
		}
	}

	if(m_mode == Mode::waiting_for_world_update) {
		while(const Chunk *chunk_ptr = host->getIChunk()) {
			InChunk chunk(*chunk_ptr);

			if(chunk.type() == ChunkType::leave) {
				handleServerDisconnect();
				return;
			}
		}
	}

	if(m_mode == Mode::world_updated) {
		host->enqueChunk(cspan("", 0), ChunkType::level_loaded, 0);
		m_mode = Mode::playing;
	}

	if(m_mode == Mode::playing) {
		double now = getTime();
		if(now - m_last_ping_sent >= 1.0) {
			auto ping_data = memorySaver();
			u8 is_pong = 0;
			ping_data.pack(is_pong, now);
			host->enqueChunk(ping_data.data(), ChunkType::ping, 0);
			m_last_ping_sent = now;
		}
		while(const Chunk *chunk_ptr = host->getIChunk()) {
			InChunk chunk(*chunk_ptr);

			if(chunk.type() == ChunkType::entity_delete || chunk.type() == ChunkType::entity_full)
				entityUpdate(chunk);
			else if(chunk.type() == ChunkType::ping) {
				if(!chunk.atEnd()) {
					u8 is_pong = 0;
					double sent_time = 0.0;
					chunk.unpack(is_pong, sent_time);
					if(is_pong == 1) {
						int rtt = clamp((int)((getTime() - sent_time) * 1000.0), 0, 9999);
						m_ping_ms = m_ping_ms == 0 ? rtt : (m_ping_ms * 3 + rtt) / 4;
					} else if(is_pong == 0) {
						auto pong_data = memorySaver();
						u8 pong = 1;
						pong_data.pack(pong, sent_time);
						host->enqueChunk(pong_data.data(), ChunkType::ping, 0);
					}
				}
			} else if(chunk.type() == ChunkType::level_info) {
				// The server reloaded the mission (retail game_setup Start Game): load the map
				// again, also when it is the same one, and answer level_loaded
				LevelInfoChunk new_info;
				new_info.load(chunk);
				m_mode = Mode::waiting_for_world_update;
				m_level_info = new_info;
				if(m_world)
					m_world->setReplicator(nullptr);
				m_world.reset();
				m_remote_interp.clear();
				break;
			} else if(chunk.type() == ChunkType::message) {
				if(m_world)
					m_world->onMessage(chunk, -1);
			} else if(chunk.type() == ChunkType::leave) {
				handleServerDisconnect();
				return;
			}
		}
	}
}

void Client::finishFrame() {
	m_timestamp++;

	if(m_server_id == -1)
		return;

	RemoteHost *host = getRemoteHost(m_server_id);
	if(!host) {
		m_server_id = -1;
		m_client_id = -1;
		m_mode = Mode::disconnected;
		return;
	}
	beginSending(m_server_id);

	if(m_mode == Mode::playing) {
		while(const Chunk *chunk_ptr = host->getIChunk()) {
			InChunk chunk(*chunk_ptr);

			if(chunk.type() == ChunkType::entity_delete || chunk.type() == ChunkType::entity_full)
				entityUpdate(chunk);
			else if(chunk.type() == ChunkType::leave) {
				finishSending();
				printf("Disconnected by server.\n");
				removeRemoteHost(m_server_id);
				m_server_id = -1;
				m_client_id = -1;
				m_mode = Mode::disconnected;
				return;
			}
		}
	}

	finishSending();

	if(host->timeout() > double(timeout)) {
		disconnect();
		m_mode = Mode::timeout;
	}
}

void Client::entityUpdate(InChunk &chunk) {
	DASSERT(chunk.type() == ChunkType::entity_full || chunk.type() == ChunkType::entity_delete);
	if(!m_world || m_mode != Mode::playing)
		return;

	int entity_id = chunk.chunkId();
	bool had_old_pos = false;
	float3 old_pos(0, 0, 0);
	if(const Actor *old_actor = m_world->refEntity<Actor>(entity_id)) {
		auto it = m_remote_interp.find(entity_id);
		old_pos = (it != m_remote_interp.end()) ? it->second.visual_pos : old_actor->pos();
		had_old_pos = true;
	}

	m_world->removeEntity(m_world->toEntityRef(entity_id));

	if(chunk.type() == ChunkType::entity_full) {
		Entity *new_entity = Entity::construct(chunk);
		m_world->addEntity(PEntity(new_entity), entity_id);

		if(Actor *new_actor = dynamic_cast<Actor *>(new_entity)) {
			if(new_actor->clientId() != m_client_id && had_old_pos) {
				float3 target_pos = new_actor->pos();
				float dist = distance(old_pos, target_pos);
				if(dist > 0.01f && dist < 12.0f) {
					RemoteInterpState st;
					st.prev_pos = old_pos;
					st.target_pos = target_pos;
					st.visual_pos = old_pos;
					st.elapsed = 0.0f;
					st.duration = 0.1f;
					m_remote_interp[entity_id] = st;
					new_actor->setPos(old_pos);
				} else {
					m_remote_interp.erase(entity_id);
				}
			} else {
				m_remote_interp.erase(entity_id);
			}
		} else {
			m_remote_interp.erase(entity_id);
		}
	} else {
		m_remote_interp.erase(entity_id);
	}
}

void Client::updateRemoteInterpolation(double time_diff) {
	if(time_diff <= 0.0 || m_remote_interp.empty())
		return;

	for(auto it = m_remote_interp.begin(); it != m_remote_interp.end();) {
		RemoteInterpState &st = it->second;
		st.elapsed += (float)time_diff;
		float t = st.duration > 1e-4f ? clamp(st.elapsed / st.duration, 0.0f, 1.0f) : 1.0f;
		st.visual_pos = lerp(st.prev_pos, st.target_pos, t);
		if(m_world) {
			if(Actor *actor = m_world->refEntity<Actor>(it->first))
				actor->setPos(st.visual_pos);
		}
		if(t >= 1.0f)
			it = m_remote_interp.erase(it);
		else
			++it;
	}
}

float3 Client::interpolatedActorPos(int entity_id, const float3 &fallback) const {
	auto it = m_remote_interp.find(entity_id);
	if(it != m_remote_interp.end())
		return it->second.visual_pos;
	return fallback;
}

void Client::sendMessage(CSpan<char> data, int target_id) {
	DASSERT(target_id == -1);
	if(m_server_id == -1)
		return;
	RemoteHost *server = getRemoteHost(m_server_id);
	if(server)
		server->enqueChunk(data, ChunkType::message, 1);
}

}
