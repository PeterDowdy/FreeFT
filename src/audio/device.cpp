// Copyright (C) Krzysztof Jakubowski <nadult@fastmail.fm>
// This file is part of FreeFT. See license.txt for details.
// Modified in fork by Peter Dowdy (2026)

#include "audio/device.h"
#include "audio/internals.h"
#include <fwk/audio/sound.h>
#include <fwk/io/file_stream.h>
#include <fwk/io/file_system.h>
#include <map>
#include <string.h>

namespace audio {

const char *errorToString(int id) {
	switch(id) {
#define CASE(e)                                                                                    \
	case e:                                                                                        \
		return #e;
		CASE(AL_NO_ERROR)
		CASE(AL_INVALID_NAME)
		CASE(AL_INVALID_ENUM)
		CASE(AL_INVALID_VALUE)
		CASE(AL_INVALID_OPERATION)
		CASE(AL_OUT_OF_MEMORY)
#undef CASE
	}
	return "UNKNOWN_ERROR";
}

void testError(const char *message) {
	int last_error = alGetError();
	if(last_error != AL_NO_ERROR)
		FATAL("%s. %s", message, errorToString(last_error));
}

void uploadToBuffer(const Sound &sound, unsigned buffer_id) {
	auto &info = sound.info();
	DASSERT(info.bits == 8 || info.bits == 16);
	u32 format = info.bits == 8 ? info.is_stereo ? AL_FORMAT_STEREO8 : AL_FORMAT_MONO8 :
				 info.is_stereo ? AL_FORMAT_STEREO16 :
								  AL_FORMAT_MONO16;

	alGetError();
	auto &data = sound.data();
	alBufferData(buffer_id, format, data.data(), data.size(), info.sampling_freq);
	testError("Error while loading data to audio buffer.");
}

namespace {

	const char *s_prefix = "data/sounds/";
	const char *s_suffix = ".wav";

	class DSound {
	  public:
		DSound() : m_id(0), m_variation_count(0) {}

		DSound(DSound &&rhs) : m_id(rhs.m_id), m_name(std::move(rhs.m_name)) {
			m_variation_count = rhs.m_variation_count;
			rhs.m_id = 0;
		}

		~DSound() {
			if(m_id)
				alDeleteBuffers(1, &m_id);
		}

		DSound(const DSound &) = delete;
		void operator=(const DSound &) = delete;

		void load() {
			DASSERT(!isRandomDummy());
			DASSERT(!m_name.empty());
			if(isLoaded())
				return;

			Sound sound;
			{
				auto ldr =
					std::move(fileLoader(format("%%%", s_prefix, m_name, s_suffix)).get()); // TODO
				sound = std::move(Sound::load(ldr).get()); // TODO
			}

			if(m_id == 0) {
				alGetError();
				alGenBuffers(1, &m_id);
				testError("Error while creating audio buffer.");
			}

			uploadToBuffer(sound, m_id);
			//TODO: alDeleteBuffers(1, &m_id);
		}

		bool isLoaded() const { return m_id != 0; }

		bool isRandomDummy() { return m_variation_count > 0; }

		int m_variation_count;
		ALuint m_id;
		string m_name;
		string m_map_name;
	};

	std::map<string, SoundIndex> s_sound_map;
	vector<DSound> s_sounds;

	ALCdevice *s_device = nullptr;
	ALCcontext *s_context = nullptr;

	uint s_sources[max_sources] = {
		0,
	};
	float s_source_volumes[max_sources] = {
		1.0f,
	};
	int s_free_sources[max_sources] = {
		0,
	};
	int s_num_free_sources = 0;
	double s_last_time = 0.0;

	float s_sfx_volume = 0.8f;
	float s_music_volume = 0.55f;
	float s_voice_volume = 1.0f;
	float s_ambient_volume = 0.8f;

	bool s_is_initialized = false;
	bool s_disabled = false;
}

bool isInitialized() { return s_is_initialized && !s_disabled; }
bool isDisabled() { return s_disabled; }

void initSoundMap() {
	if(!s_sound_map.empty())
		return;

	s_sounds.clear();

	vector<std::map<string, SoundIndex>::iterator> iters;

	auto file_entries = findFiles(s_prefix);
	iters.resize(file_entries.size(), s_sound_map.end());

	string suffix = s_suffix;
	int sound_count = 0;

	for(int n = 0; n < (int)file_entries.size(); n++) {
		string name = (string)file_entries[n].path;
		removePrefix(name, s_prefix);

		string spec_name = toLower(name);

		if(removeSuffix(spec_name, suffix)) {
			name.resize(spec_name.size());
			file_entries[n].path = name;

			while(spec_name.back() >= '0' && spec_name.back() <= '9')
				spec_name.pop_back();

			auto it = s_sound_map.find(spec_name);
			if(it == s_sound_map.end())
				it = s_sound_map.emplace(spec_name, SoundIndex{0, 0}).first;
			it->second.variation_count++;
			iters[n] = it;
			sound_count++;
		}
	}

	sound_count += (int)s_sound_map.size(); // random dummies
	s_sounds.resize(sound_count);
	sound_count = 0;

	for(auto it = s_sound_map.begin(); it != s_sound_map.end(); ++it) {
		it->second.first_idx = sound_count;
		sound_count += it->second.variation_count + 1;
		it->second.variation_count = 0;
	}

	for(int n = 0; n < (int)iters.size(); n++) {
		auto it = iters[n];
		if(it == s_sound_map.end())
			continue;
		SoundIndex &idx = it->second;
		s_sounds[idx.first_idx].m_map_name = it->first;
		s_sounds[idx.first_idx + ++idx.variation_count].m_name = file_entries[n].path;
	}

	for(auto it = s_sound_map.begin(); it != s_sound_map.end(); ++it)
		s_sounds[it->second.first_idx].m_variation_count = it->second.variation_count;
}

//TODO: select output device
void initDevice() {
	ASSERT(!s_is_initialized);
	if(s_disabled)
		return;

	{
		s_device = alcOpenDevice(0);
		if(!s_device) {
			fprintf(stderr, "Audio disabled: failed to open OpenAL device\n");
			s_disabled = true;
			return;
		}

		s_context = alcCreateContext(s_device, 0);
		if(!s_context) {
			fprintf(stderr, "Audio disabled: failed to open OpenAL device\n");
			alcCloseDevice(s_device);
			s_device = nullptr;
			s_disabled = true;
			return;
		}
		alcMakeContextCurrent(s_context);

		alGetError();
		alGenSources(max_sources, (ALuint *)s_sources);
		if(alGetError() != AL_NO_ERROR) {
			fprintf(stderr, "Audio disabled: failed to open OpenAL device\n");
			alcMakeContextCurrent(nullptr);
			alcDestroyContext(s_context);
			s_context = nullptr;
			alcCloseDevice(s_device);
			s_device = nullptr;
			s_disabled = true;
			return;
		}
		for(int n = 0; n < max_sources; n++)
			s_source_volumes[n] = 1.0f;

		alDistanceModel(AL_LINEAR_DISTANCE_CLAMPED);
		alSpeedOfSound(16.666666f * 343.3);

		initSoundMap();
		initMusicDevice();

		s_is_initialized = true;
	}
	// TODO: finally:
	// alcDestroyContext(s_context);
	// alcCloseDevice(s_device);

	s_last_time = getTime() - 1.0 / 60.0;
	tick();

	atexit(freeDevice);
}

void freeDevice() {
	if(s_disabled || !s_is_initialized)
		return;

	freeMusicDevice();

	alDeleteSources(max_sources, s_sources);
	memset(s_sources, 0, sizeof(s_sources));
	s_num_free_sources = 0;

	s_sound_map.clear();
	s_sounds.clear();

	if(s_context) {
		alcDestroyContext(s_context);
		s_context = nullptr;
	}
	if(s_device) {
		alcCloseDevice(s_device);
		s_device = nullptr;
	}
	s_is_initialized = false;
}

void tick() {
	if(s_disabled || !s_is_initialized)
		return;

	s_num_free_sources = 0;
	for(int n = 0; n < max_sources; n++) {
		ALint state;
		alGetSourcei(s_sources[n], AL_SOURCE_STATE, &state);
		if(state != AL_PLAYING)
			s_free_sources[s_num_free_sources++] = n;
	}

	//		printf("active: %d\n", max_sources - s_num_free_sources);

	double time = getTime();
	double time_delta = time - s_last_time;
	s_last_time = time;
	tickMusic(time_delta);
}

void printInfo() {
	if(s_disabled || !s_is_initialized)
		return;

	printf("OpenAL vendor: %s\nOpenAL extensions:\n", alGetString(AL_VENDOR));
	const char *text = alcGetString(s_device, ALC_EXTENSIONS);
	while(*text) {
		putc(*text == ' ' ? '\n' : *text, stdout);
		text++;
	}
	printf("\n");
}

namespace {
	const float s_max_distance = 500.0f;
	const float s_reference_distance = 10.0f;
	float s_units_per_meter = 1.0f;
	float3 s_listener_pos(0.0f, 0.0f, 0.0f);
}

void setListener(const float3 &pos, const float3 &vel, const float3 &dir) {
	s_listener_pos = pos;
	if(s_disabled || !s_is_initialized)
		return;

	alListener3f(AL_POSITION, pos.x, pos.y, pos.z);
	alListener3f(AL_VELOCITY, vel.x, vel.y, vel.z);
	float v[6] = {dir.x, dir.y, dir.z, 0.0f, 1.0f, 0.0f};
	alListenerfv(AL_ORIENTATION, v);
}

void setUnits(float meter) {
	if(meter <= 0.0f)
		return;
	s_units_per_meter = meter;
	if(s_disabled || !s_is_initialized)
		return;

	alDistanceModel(AL_INVERSE_DISTANCE_CLAMPED);
	alSpeedOfSound(343.3f * s_units_per_meter);

	float ref_dist = s_reference_distance * s_units_per_meter;
	float max_dist = s_max_distance * s_units_per_meter;
	for(int n = 0; n < max_sources; n++) {
		if(s_sources[n] == 0)
			continue;
		alSourcef(s_sources[n], AL_REFERENCE_DISTANCE, ref_dist);
		alSourcef(s_sources[n], AL_MAX_DISTANCE, max_dist);
	}
}

void setSfxVolume(float v) {
	s_sfx_volume = clamp(v, 0.0f, 1.0f);
	if(s_disabled || !s_is_initialized)
		return;
	for(int n = 0; n < max_sources; n++) {
		if(s_sources[n] == 0)
			continue;
		ALint state = AL_STOPPED;
		alGetSourcei(s_sources[n], AL_SOURCE_STATE, &state);
		if(state == AL_PLAYING || state == AL_PAUSED)
			alSourcef(s_sources[n], AL_GAIN, clamp(s_source_volumes[n] * s_sfx_volume, 0.0f, 1.0f));
	}
}

float sfxVolume() { return s_sfx_volume; }

void setMusicVolume(float v) { s_music_volume = clamp(v, 0.0f, 1.0f); }

static bool s_music_disabled = false;
// Retail "-nomusic": music stays silent regardless of the Music slider
void disableMusic(bool disabled) { s_music_disabled = disabled; }
float musicVolume() { return s_music_disabled ? 0.0f : s_music_volume; }

void setVoiceVolume(float v) { s_voice_volume = clamp(v, 0.0f, 1.0f); }

float voiceVolume() { return s_voice_volume; }

void setAmbientVolume(float v) { s_ambient_volume = clamp(v, 0.0f, 1.0f); }

float ambientVolume() { return s_ambient_volume; }

static float s_movies_volume = 0.8f;
void setMoviesVolume(float v) { s_movies_volume = clamp(v, 0.0f, 1.0f); }
float moviesVolume() { return s_movies_volume; }

static DSound *accessSound(int sound_id) {
	if(s_disabled || !s_is_initialized || sound_id == -1)
		return nullptr;
	DASSERT(sound_id >= 0 && sound_id < (int)s_sounds.size());
	return &s_sounds[sound_id];
}

void loadSound(int sound_id) {
	if(s_disabled || !s_is_initialized)
		return;
	DSound *sound = accessSound(sound_id);
	if(sound && !sound->isLoaded()) {
		if(sound->isRandomDummy()) {
			for(int i = 0; i < sound->m_variation_count; i++)
				loadSound(sound_id + 1 + i);
		} else
			sound->load();
	}
}

uint prepSource(int sound_id) {
	if(s_disabled || !s_is_initialized)
		return 0;
	DSound *sound = accessSound(sound_id);
	if(!sound)
		return 0;

	if(sound->isRandomDummy()) {
		//TODO: more control over randomization?
		sound_id += 1 + (rand() % sound->m_variation_count);
		sound = accessSound(sound_id);
		DASSERT(sound);
	}

	if(!sound->isLoaded()) {
		loadSound(sound_id);
		if(!sound->isLoaded())
			return 0;
	}

	if(!s_num_free_sources)
		return 0;

	int slot = s_free_sources[--s_num_free_sources];
	s_source_volumes[slot] = 1.0f;
	uint source_id = s_sources[slot];
	alSourcei(source_id, AL_BUFFER, sound->m_id);
	alSourcef(source_id, AL_ROLLOFF_FACTOR, 1.0f);
	alSourcef(source_id, AL_MAX_DISTANCE, s_max_distance * s_units_per_meter);
	alSourcef(source_id, AL_REFERENCE_DISTANCE, s_reference_distance * s_units_per_meter);
	alSource3f(source_id, AL_DIRECTION, 0.0f, 0.0f, 0.0f);
	alSourcef(source_id, AL_GAIN, clamp(s_sfx_volume, 0.0f, 1.0f));
	return (int)source_id;
}

static const EnumMap<game::SoundType, float> s_sound_rolloffs = {{3.0f, 1.0f, 1.5f}};

void playSound(int sound_id, game::SoundType sound_type, const float3 &pos, const float3 &vel) {
	if(s_disabled || !s_is_initialized)
		return;
	float max_dist = s_max_distance * s_units_per_meter;
	if(distance(pos, s_listener_pos) > max_dist / s_sound_rolloffs[sound_type])
		return;

	uint source_id = prepSource(sound_id);
	if(!source_id)
		return;

	alSource3f(source_id, AL_POSITION, pos.x, pos.y, pos.z);
	alSource3f(source_id, AL_VELOCITY, vel.x, vel.y, vel.z);
	alSourcei(source_id, AL_SOURCE_RELATIVE, AL_FALSE);
	alSourcef(source_id, AL_ROLLOFF_FACTOR, s_sound_rolloffs[sound_type]);

	alSourcePlay(source_id);
}

void playSound(int sound_id, float volume) {
	if(s_disabled || !s_is_initialized)
		return;
	uint source_id = prepSource(sound_id);
	if(!source_id)
		return;

	for(int n = 0; n < max_sources; n++) {
		if(s_sources[n] == source_id) {
			s_source_volumes[n] = volume;
			break;
		}
	}

	alSource3f(source_id, AL_POSITION, 0.0f, 0.0f, 0.0f);
	alSource3f(source_id, AL_VELOCITY, 0.0f, 0.0f, 0.0f);
	alSourcei(source_id, AL_SOURCE_RELATIVE, AL_TRUE);
	alSourcef(source_id, AL_GAIN, clamp(volume * s_sfx_volume, 0.0f, 1.0f));
	alSourcePlay(source_id);
}

const SoundIndex findSound(const char *locase_name) {
	if(s_sound_map.empty())
		return SoundIndex();

	auto it = s_sound_map.find(locase_name);
	SoundIndex out = it == s_sound_map.end() ? SoundIndex() : it->second;
	return out;
}

void playSound(const char *locase_name, float volume) { playSound(findSound(locase_name), volume); }

void SoundIndex::save(MemoryStream &sr) const {
	const DSound *sound =
		first_idx >= 0 && first_idx < (int)s_sounds.size() ? &s_sounds[first_idx] : nullptr;
	int offset = 0;

	while(sound && sound->m_map_name.empty())
		sound = &s_sounds[first_idx - ++offset];
	const string &name = sound ? sound->m_map_name : string();

	sr << name;
	encodeInt(sr, offset);
}

void SoundIndex::load(MemoryStream &sr) {
	string name;
	sr >> name;
	int offset = decodeInt(sr);

	*this = findSound(name.c_str());

	if(first_idx != -1 && offset > 0 && offset <= variation_count) {
		first_idx = specificId(offset - 1);
		variation_count = 0;
	}
}

}
