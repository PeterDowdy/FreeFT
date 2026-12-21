// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "net/socket.h"

#include <cstdlib>
#include <random>

#ifdef _WIN32

typedef int socklen_t;
#include <winsock2.h>

#else

#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#endif

//#define RELIABILITY_TEST
#ifdef RELIABILITY_TEST
static bool isDropped() { return rand() % 1024 < 500; }
#endif

//#define LOG_PACKETS

namespace net {

static void toSockAddr(const Address &in, sockaddr_in *out) {
	memset(out, 0, sizeof(sockaddr_in));
	out->sin_family = AF_INET;
	out->sin_addr.s_addr = htonl(in.ip);
	out->sin_port = htons(in.port);
}

static void fromSockAddr(const sockaddr_in *in, Address &out) {
	out.ip = ntohl(in->sin_addr.s_addr);
	out.port = ntohs(in->sin_port);
}

Ex<u32> resolveName(ZStr name) {
	DASSERT(name);

	struct hostent *hp = gethostbyname(name.c_str());
	if(!hp)
		return FWK_ERROR("Error while getting host name");
	sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	memcpy(&addr.sin_addr, hp->h_addr_list[0], hp->h_length);
	return htonl(addr.sin_addr.s_addr);
}

void decomposeIp(u32 ip, u8 elems[4]) {
	for(int n = 0; n < 4; n++)
		elems[3 - n] = (ip >> (n * 8)) & 0xff;
}

// mp29: a port of its own generator, not std::rand(): the game's rolls (skills, friendly fire,
// chems) use std::rand(), so a port taken by another process (a bind retry draws again) shifted
// every roll of the game; two freeft_mp_stress runs with the same --seed then played different
// games, and a run's result depended on what else was running
int randomPort() {
	static std::mt19937 gen(std::random_device{}());
	return 50000 + int(gen() % 16530u);
}

static Address s_lobby_server_override;

void setLobbyServerAddress(NetAddress addr) { s_lobby_server_override = addr; }

Ex<Address> lobbyServerAddress() {
	if(s_lobby_server_override.isValid())
		return s_lobby_server_override;

	const char *env_host = std::getenv("FREEFT_LOBBY_HOST");
	const char *env_port = std::getenv("FREEFT_LOBBY_PORT");
	const char *host = (env_host && env_host[0]) ? env_host : "127.0.0.1";
	u16 port = 50000;
	if(env_port && env_port[0]) {
		int parsed = std::atoi(env_port);
		if(parsed > 0 && parsed <= 65535)
			port = (u16)parsed;
	}
	return Address(EX_PASS(resolveName(host)), port);
}

Address::Address(u16 port) : port(port), ip(htonl(INADDR_ANY)) {}

const string Address::toString() const {
	char buf[64];
	unsigned char elems[4];

	decomposeIp(ip, elems);
	sprintf(buf, "%d.%d.%d.%d:%d", (int)elems[0], (int)elems[1], (int)elems[2], (int)elems[3],
			(int)port);
	return string(buf);
}

PacketInfo::PacketInfo(SeqNumber packet_id, int current_id_, int remote_id_, PacketFlags flags_)
	: protocol_id(valid_protocol_id), packet_id(packet_id) {
	DASSERT(current_id_ >= -1 && current_id_ <= max_host_id);
	DASSERT(remote_id_ >= -1 && remote_id_ <= max_host_id);

	current_id = current_id_;
	remote_id = remote_id_;
	flags = flags_;
}

void PacketInfo::save(MemoryStream &sr) const {
	sr.pack(protocol_id, packet_id, current_id, remote_id, flags.bits);
}
void PacketInfo::load(MemoryStream &sr) {
	u8 flags_;
	sr.unpack(protocol_id, packet_id, current_id, remote_id, flags_);
	flags = PacketFlags(flags_);
	// TODO: checks
}

InPacket::InPacket() : MemoryStream(cspan("", 0)) {}
InPacket::InPacket(PodVector<char> data) : MemoryStream(std::move(data), true) { info.load(*this); }
InPacket::InPacket(InPacket &&) = default;
InPacket &InPacket::operator=(InPacket &&rhs) = default;

OutPacket::OutPacket(PacketInfo info) : MemoryStream(memorySaver(limits::packet_size)), info(info) {
	info.save(*this);
}

Ex<Socket> Socket::make(const Address &address) {
#ifdef _WIN32
	static bool wsock_initialized = false;
	if(!wsock_initialized) {
		WSAData data;
		WSAStartup(0x2020, &data);
		wsock_initialized = true;
	}
#endif
	auto fd = socket(AF_INET, SOCK_DGRAM, 0);
#ifdef _WIN32
	if(fd == INVALID_SOCKET)
#else
	if(fd == -1)
#endif
		return FWK_ERROR("Error while creating socket");

	sockaddr_in addr;
	toSockAddr(address, &addr);
	if(bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
#ifdef _WIN32
		closesocket(fd);
#else
		::close(fd);
#endif
		return FWK_ERROR("Error while binding address to socket");
	}

#ifdef _WIN32
	unsigned long int non_blocking = 1;
	ioctlsocket(fd, FIONBIO, &non_blocking);
#else
	fcntl(fd, F_SETFL, O_NONBLOCK);
#endif
	Socket out;
	out.m_fd = fd;
	return out;
}

Socket::~Socket() { close(); }

void Socket::close() {
	if(m_fd) {
#ifdef _WIN32
		closesocket(m_fd);
#else
		::close(m_fd);
#endif
		m_fd = 0;
	}
}

u16 Socket::boundPort() const {
	if(!m_fd)
		return 0;
	sockaddr_in addr;
	socklen_t addr_len = sizeof(addr);
	if(getsockname(m_fd, (struct sockaddr *)&addr, &addr_len) < 0)
		return 0;
	return ntohs(addr.sin_port);
}

Socket::Socket(Socket &&rhs) : m_fd(rhs.m_fd) { rhs.m_fd = 0; }

void Socket::operator=(Socket &&rhs) {
	if(&rhs == this)
		return;
	swap(m_fd, rhs.m_fd);
	rhs.close();
}

int Socket::receive(Span<char> buffer, Address &source) {
	DASSERT(m_fd);

	sockaddr_in addr;
	socklen_t addr_len = sizeof(addr);
	int len = recvfrom(m_fd, buffer.data(), buffer.size(), 0, (struct sockaddr *)&addr, &addr_len);
	fromSockAddr(&addr, source);

#ifdef RELIABILITY_TEST
	if(isDropped())
		return 0;
#endif

	//TODO: handle errors
	return len < 0 ? 0 : len;
}

namespace {

static constexpr int s_compress_min_payload = 256;

static u64 s_encryption_key = 0;

u64 activeEncryptionKey() {
	static bool initialized = false;
	if(!initialized) {
		initialized = true;
		const char *env_key = std::getenv("FREEFT_NET_KEY");
		if(env_key && env_key[0]) {
			u64 h = 14695981039346656037ull;
			for(const unsigned char *p = reinterpret_cast<const unsigned char *>(env_key); *p;
				++p) {
				h ^= (u64)(*p);
				h *= 1099511628211ull;
			}
			h += 0x9e3779b97f4a7c15ull;
			h = (h ^ (h >> 30)) * 0xbf58476d1ce4e5b9ull;
			h = (h ^ (h >> 27)) * 0x94d049bb133111ebull;
			h = h ^ (h >> 31);
			s_encryption_key = h ? h : 0x9e3779b97f4a7c15ull;
		}
	}
	return s_encryption_key;
}

// Symmetric SplitMix64 + XorShift64* stream cipher keyed by (session_key ^ packet_id).
void xorStreamCipher(Span<char> payload, u64 session_key, SeqNumber packet_id) {
	if(payload.empty())
		return;
	u64 z = (session_key ^ (u64)(u32)packet_id) + 0x9e3779b97f4a7c15ull;
	z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
	z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
	u64 state = z ^ (z >> 31);
	if(state == 0)
		state = 0x2545f4914f6cdd1dull;

	auto nextWord = [&]() -> u64 {
		state ^= state >> 12;
		state ^= state << 25;
		state ^= state >> 27;
		return state * 0x2545f4914f6cdd1dull;
	};

	u8 *bytes = reinterpret_cast<u8 *>(payload.data());
	int n = payload.size();
	int i = 0;
	while(i + 8 <= n) {
		u64 ks = nextWord();
		for(int b = 0; b < 8; b++)
			bytes[i + b] ^= (u8)((ks >> (b * 8)) & 0xffu);
		i += 8;
	}
	if(i < n) {
		u64 ks = nextWord();
		for(int b = 0; i + b < n; b++)
			bytes[i + b] ^= (u8)((ks >> (b * 8)) & 0xffu);
	}
}

// Lightweight symmetric RLE + 256-byte sliding-window LZ byte compressor.
// Token byte `t`:
//   0x00..0x7F: literal run of (t + 1) raw bytes (1..128)
//   0x80..0xBF: RLE run of (t - 0x80 + 3) copies of the next 1 byte (3..66)
//   0xC0..0xFF: LZ match of (t - 0xC0 + 3) bytes at back-distance (next_byte + 1) (1..256)
void compressPayload(CSpan<char> src, PodVector<char> &dst) {
	dst.clear();
	dst.reserve(src.size());
	const u8 *in = reinterpret_cast<const u8 *>(src.data());
	int n = src.size();
	int i = 0;
	int lit_start = 0;

	auto pushByte = [&](char b) {
		int old_size = (int)dst.size();
		dst.resize(old_size + 1);
		dst[old_size] = b;
	};

	auto flushLiterals = [&](int end) {
		while(lit_start < end) {
			int chunk = min(128, end - lit_start);
			pushByte(static_cast<char>(static_cast<u8>(chunk - 1)));
			int old_size = (int)dst.size();
			dst.resize(old_size + chunk);
			memcpy(dst.data() + old_size, in + lit_start, chunk);
			lit_start += chunk;
		}
	};

	while(i < n) {
		int rle_len = 1;
		while(i + rle_len < n && rle_len < 66 && in[i + rle_len] == in[i])
			rle_len++;

		int best_lz_len = 0;
		int best_lz_dist = 0;
		if(rle_len < 66 && i > 0 && n - i >= 3) {
			int max_dist = min(256, i);
			int max_len = min(66, n - i);
			for(int dist = 1; dist <= max_dist; dist++) {
				if(in[i - dist] != in[i] || in[i - dist + 1] != in[i + 1] ||
				   in[i - dist + 2] != in[i + 2])
					continue;
				int len = 3;
				while(len < max_len && in[i - dist + len] == in[i + len])
					len++;
				if(len > best_lz_len) {
					best_lz_len = len;
					best_lz_dist = dist;
					if(best_lz_len == max_len)
						break;
				}
			}
		}

		if(rle_len >= 3 && rle_len >= best_lz_len) {
			flushLiterals(i);
			pushByte(static_cast<char>(static_cast<u8>(0x80 + (rle_len - 3))));
			pushByte(static_cast<char>(in[i]));
			i += rle_len;
			lit_start = i;
		} else if(best_lz_len >= 3) {
			flushLiterals(i);
			pushByte(static_cast<char>(static_cast<u8>(0xC0 + (best_lz_len - 3))));
			pushByte(static_cast<char>(static_cast<u8>(best_lz_dist - 1)));
			i += best_lz_len;
			lit_start = i;
		} else {
			i++;
		}
	}

	flushLiterals(n);
}

bool decompressPayload(CSpan<char> src, PodVector<char> &dst, int max_out_size) {
	dst.clear();
	const u8 *in = reinterpret_cast<const u8 *>(src.data());
	int in_size = src.size();
	int pos = 0;

	while(pos < in_size) {
		u8 tag = in[pos++];
		if(tag < 0x80) {
			int len = (int)tag + 1;
			if(pos + len > in_size || (int)dst.size() + len > max_out_size)
				return false;
			int old_size = (int)dst.size();
			dst.resize(old_size + len);
			memcpy(dst.data() + old_size, in + pos, len);
			pos += len;
		} else if(tag < 0xC0) {
			int len = (int)(tag - 0x80) + 3;
			if(pos >= in_size || (int)dst.size() + len > max_out_size)
				return false;
			char val = static_cast<char>(in[pos++]);
			int old_size = (int)dst.size();
			dst.resize(old_size + len);
			memset(dst.data() + old_size, val, len);
		} else {
			int len = (int)(tag - 0xC0) + 3;
			if(pos >= in_size || (int)dst.size() + len > max_out_size)
				return false;
			int dist = (int)in[pos++] + 1;
			if(dist > (int)dst.size())
				return false;
			int old_size = (int)dst.size();
			dst.resize(old_size + len);
			for(int k = 0; k < len; k++)
				dst[old_size + k] = dst[old_size - dist + k];
		}
	}
	return true;
}

}

RecvResult Socket::receive(InPacket &packet, Address &source) {
	auto data = packet.extractBuffer();
	data.resize(limits::recv_packet_size);

	auto new_size = receive(data, source);
	if(new_size == 0)
		return RecvResult::empty;
	if(new_size < PacketInfo::header_size)
		return RecvResult::invalid;

	data.resize(new_size);

	MemoryStream hdr_reader(cspan(data.data(), PacketInfo::header_size));
	PacketInfo hdr_info;
	hdr_info.load(hdr_reader);
	if(!hdr_info.valid())
		return RecvResult::invalid;

	if(hdr_info.flags & PacketFlag::encrypted) {
		u64 enc_key = activeEncryptionKey();
		if(enc_key == 0)
			return RecvResult::invalid;
		int payload_len = new_size - PacketInfo::header_size;
		if(payload_len > 0)
			xorStreamCipher(span(data.data() + PacketInfo::header_size, payload_len), enc_key,
							hdr_info.packet_id);
		hdr_info.flags &= ~PacketFlags(PacketFlag::encrypted);
		MemoryStream hdr_writer = memorySaver(PacketInfo::header_size);
		hdr_info.save(hdr_writer);
		memcpy(data.data(), hdr_writer.data().data(), PacketInfo::header_size);
	}

	if(hdr_info.flags & PacketFlag::compressed) {
		PodVector<char> raw_payload;
		int max_payload = limits::recv_packet_size - PacketInfo::header_size;
		if(!decompressPayload(
			   cspan(data.data() + PacketInfo::header_size, new_size - PacketInfo::header_size),
			   raw_payload, max_payload))
			return RecvResult::invalid;

		hdr_info.flags &= ~PacketFlags(PacketFlag::compressed);
		MemoryStream hdr_writer = memorySaver(PacketInfo::header_size);
		hdr_info.save(hdr_writer);

		PodVector<char> rebuilt(PacketInfo::header_size + (int)raw_payload.size());
		memcpy(rebuilt.data(), hdr_writer.data().data(), PacketInfo::header_size);
		if(!raw_payload.empty())
			memcpy(rebuilt.data() + PacketInfo::header_size, raw_payload.data(),
				   raw_payload.size());
		packet = std::move(rebuilt);
		return packet.info.valid() ? RecvResult::valid : RecvResult::invalid;
	}

	packet = std::move(data);
	return packet.info.valid() ? RecvResult::valid : RecvResult::invalid;
}

void Socket::send(CSpan<char> data, const Address &target) {
	DASSERT(m_fd);

	PodVector<char> transformed_packet;
	CSpan<char> wire_data = data;

	int payload_size = data.size() - PacketInfo::header_size;
	if(payload_size > s_compress_min_payload) {
		MemoryStream hdr_reader(cspan(data.data(), PacketInfo::header_size));
		PacketInfo hdr_info;
		hdr_info.load(hdr_reader);
		if(hdr_info.valid() && !(hdr_info.flags & PacketFlag::compressed)) {
			PodVector<char> comp_payload;
			compressPayload(cspan(data.data() + PacketInfo::header_size, payload_size),
							comp_payload);
			if((int)comp_payload.size() < payload_size) {
				hdr_info.flags |= PacketFlag::compressed;
				MemoryStream hdr_writer = memorySaver(PacketInfo::header_size);
				hdr_info.save(hdr_writer);

				transformed_packet.resize(PacketInfo::header_size + (int)comp_payload.size());
				memcpy(transformed_packet.data(), hdr_writer.data().data(),
					   PacketInfo::header_size);
				if(!comp_payload.empty())
					memcpy(transformed_packet.data() + PacketInfo::header_size, comp_payload.data(),
						   comp_payload.size());
				wire_data = transformed_packet;
			}
		}
	}

	u64 enc_key = activeEncryptionKey();
	if(enc_key != 0 && wire_data.size() >= PacketInfo::header_size) {
		MemoryStream hdr_reader(cspan(wire_data.data(), PacketInfo::header_size));
		PacketInfo hdr_info;
		hdr_info.load(hdr_reader);
		if(hdr_info.valid() && !(hdr_info.flags & PacketFlag::encrypted)) {
			if(wire_data.data() != transformed_packet.data()) {
				transformed_packet.resize(wire_data.size());
				memcpy(transformed_packet.data(), wire_data.data(), wire_data.size());
			}
			int enc_payload_len = (int)transformed_packet.size() - PacketInfo::header_size;
			if(enc_payload_len > 0)
				xorStreamCipher(
					span(transformed_packet.data() + PacketInfo::header_size, enc_payload_len),
					enc_key, hdr_info.packet_id);
			hdr_info.flags |= PacketFlag::encrypted;
			MemoryStream hdr_writer = memorySaver(PacketInfo::header_size);
			hdr_info.save(hdr_writer);
			memcpy(transformed_packet.data(), hdr_writer.data().data(), PacketInfo::header_size);
			wire_data = transformed_packet;
		}
	}

	sockaddr_in addr;
	toSockAddr(target, &addr);
	int ret = sendto(m_fd, wire_data.data(), wire_data.size(), 0, (struct sockaddr *)&addr,
					 sizeof(addr));
	if(ret < 0) {
		//TODO: handle errors
	}
}
}
