// ---------------------------------------------------------------------------
// miniaudio_bass_compat.cpp
//
// Implementation of the BASS-style channel/stream API on top of miniaudio
// ---------------------------------------------------------------------------
// license:BSD-3-Clause
// ---------------------------------------------------------------------------

#include <miniaudio/miniaudio.h>

#include "miniaudio_bass_compat.hpp"
#include "miniaudio_private.h"
#include "altsound_data.hpp"
#include "altsound_logger.hpp"

#include <unordered_map>
#include <mutex>

extern StreamArray channel_stream;
extern AltsoundLogger alog;
extern std::unordered_map<unsigned int, _internal_stream_data> g_streamMap;
extern std::mutex g_streamMapMutex;
extern uint32_t g_nextStreamId;
extern uint32_t g_channels;
extern uint32_t g_sampleRate;
extern ma_engine* g_engine;

std::vector<EndedStream> g_endedStreams;
std::mutex g_endedMutex;

// Fired by miniAudio (audio thread) the moment a non-looping sound reaches its
// end. We only mark the stream and queue its SYNCPROC here; the actual firing
// (which frees the sound) happens later from the engine's onProcess, as the
// sound must not be uninitialized from within this callback
static void MiniAudio_StreamEndCallback(void* pUserData, ma_sound* pSound)
{
	const unsigned int hstream = static_cast<unsigned int>(reinterpret_cast<uintptr_t>(pUserData));

	std::lock_guard<std::mutex> lock(g_streamMapMutex);
	auto it = g_streamMap.find(hstream);
	if (it == g_streamMap.end())
		return;

	it->second.playing = false;
	if (it->second.sync_callback) {
		std::lock_guard<std::mutex> endLock(g_endedMutex);
		g_endedStreams.push_back({ it->second.sync_callback, it->second.hsync, hstream, it->second.sync_userdata });
	}
}

unsigned int MiniAudio_StreamCreateFile(bool mem, const std::string& file, unsigned long long length, bool loop,
                                        uint64_t loop_start, uint64_t loop_end)
{
	if (file.empty()) {
		MiniAudio_ErrorSetCode(MA_INVALID_ARGS);
		return MINIAUDIO_NO_STREAM;
	}

	ma_decoder_config config = altsound_ma_decoder_config_init(ma_format_f32, g_channels, g_sampleRate);
	ma_decoder* decoder = new ma_decoder();
	ma_result result = altsound_ma_decoder_init_file(file.c_str(), &config, decoder);
	if (result != MA_SUCCESS) {
		MiniAudio_ErrorSetCode(result);
		delete decoder;
		return MINIAUDIO_NO_STREAM;
	}

	if (loop && (loop_start != 0 || loop_end != 0)) {
		// The decoder delivers frames at the engine's rate: convert from the file's rate
		const uint32_t rate_in = decoder->converter.sampleRateIn;
		const uint32_t rate_out = decoder->outputSampleRate;
		auto convert = [&](uint64_t frame) {
			return (rate_in == 0 || rate_in == rate_out) ? frame : frame * rate_out / rate_in;
		};
		const ma_uint64 beg = convert(loop_start);
		const ma_uint64 end = loop_end ? convert(loop_end) : ~(ma_uint64)0;
		result = altsound_ma_data_source_set_loop_point_in_pcm_frames(decoder, beg, end);
		if (result != MA_SUCCESS) {
			// e.g. LOOP_END beyond the end of the file: loop the whole file
			ALT_WARNING(0, "Invalid loop points %llu..%llu for %s, looping the whole file",
			            (unsigned long long)loop_start, (unsigned long long)loop_end, file.c_str());
		}
	}

	ma_sound* sound = new ma_sound();
	result = altsound_ma_sound_init_from_decoder(g_engine, decoder, MA_SOUND_FLAG_NO_SPATIALIZATION | MA_SOUND_FLAG_NO_PITCH, sound);
	if (result != MA_SUCCESS) {
		MiniAudio_ErrorSetCode(result);
		altsound_ma_decoder_uninit(decoder);
		delete decoder;
		delete sound;
		return MINIAUDIO_NO_STREAM;
	}

	altsound_ma_sound_set_looping(sound, loop ? MA_TRUE : MA_FALSE);

	unsigned int hstream = g_nextStreamId++;

	altsound_ma_sound_set_end_callback(sound, MiniAudio_StreamEndCallback, reinterpret_cast<void*>(static_cast<uintptr_t>(hstream)));

	std::lock_guard<std::mutex> lock(g_streamMapMutex);
	g_streamMap[hstream] = {
		.decoder = decoder,
		.sound = sound,
		.playing = false,
		.paused = false,
		.looping = loop,
		.sample_rate = decoder->outputSampleRate,
		.channels = decoder->outputChannels,
		.sync_callback = nullptr,
		.sync_userdata = nullptr
	};

	MiniAudio_ErrorSetCode(MA_SUCCESS);
	return hstream;
}

bool MiniAudio_ChannelSetVolume(unsigned int hstream, float value)
{
	if (hstream == MINIAUDIO_NO_STREAM) {
		MiniAudio_ErrorSetCode(MA_INVALID_ARGS);
		return false;
	}

	std::lock_guard<std::mutex> lock(g_streamMapMutex);
	auto it = g_streamMap.find(hstream);
	if (it == g_streamMap.end()) {
		MiniAudio_ErrorSetCode(MA_INVALID_ARGS);
		return false;
	}

	it->second.volume = value;
	if (it->second.sound)
		altsound_ma_sound_set_volume(it->second.sound, value);
	MiniAudio_ErrorSetCode(MA_SUCCESS);
	return true;
}

bool MiniAudio_ChannelGetVolume(unsigned int hstream, float& value)
{
	if (hstream == MINIAUDIO_NO_STREAM) {
		MiniAudio_ErrorSetCode(MA_INVALID_ARGS);
		return false;
	}

	std::lock_guard<std::mutex> lock(g_streamMapMutex);
	const auto it = g_streamMap.find(hstream);
	if (it == g_streamMap.end()) {
		MiniAudio_ErrorSetCode(MA_INVALID_ARGS);
		return false;
	}

	value = it->second.volume;
	MiniAudio_ErrorSetCode(MA_SUCCESS);
	return true;
}

bool MiniAudio_ChannelSetFade(unsigned int hstream, float value, unsigned int ms)
{
	if (hstream == MINIAUDIO_NO_STREAM) {
		MiniAudio_ErrorSetCode(MA_INVALID_ARGS);
		return false;
	}

	std::lock_guard<std::mutex> lock(g_streamMapMutex);
	auto it = g_streamMap.find(hstream);
	if (it == g_streamMap.end()) {
		MiniAudio_ErrorSetCode(MA_INVALID_ARGS);
		return false;
	}

	if (it->second.sound) {
		if (ms == 0)
			altsound_ma_sound_set_fade_in_pcm_frames(it->second.sound, value, value, 0);
		else
			altsound_ma_sound_set_fade_in_milliseconds(it->second.sound, -1.0f, value, ms); // -1: from the current level
	}
	MiniAudio_ErrorSetCode(MA_SUCCESS);
	return true;
}

unsigned int MiniAudio_ChannelSetSync(unsigned int hstream, unsigned int type, void* proc, void* user)
{
	if (hstream == MINIAUDIO_NO_STREAM || !proc) {
		MiniAudio_ErrorSetCode(MA_INVALID_ARGS);
		return 0;
	}

	std::lock_guard<std::mutex> lock(g_streamMapMutex);
	auto it = g_streamMap.find(hstream);
	if (it == g_streamMap.end()) {
		MiniAudio_ErrorSetCode(MA_INVALID_ARGS);
		return 0;
	}

	if (type & MINIAUDIO_SYNC_END) {
		it->second.sync_callback = reinterpret_cast<SYNCPROC>(proc);
		it->second.sync_userdata = user;

		static unsigned int sync_id = 1;
		unsigned int hsync = sync_id++;
		it->second.hsync = hsync;
		MiniAudio_ErrorSetCode(MA_SUCCESS);
		return hsync;
	}
	MiniAudio_ErrorSetCode(MA_ERROR);
	return 0;
}

bool MiniAudio_ChannelPlay(unsigned int hstream, bool restart)
{
	if (hstream == MINIAUDIO_NO_STREAM) {
		MiniAudio_ErrorSetCode(MA_INVALID_ARGS);
		return false;
	}

	std::lock_guard<std::mutex> lock(g_streamMapMutex);
	auto it = g_streamMap.find(hstream);
	if (it == g_streamMap.end()) {
		MiniAudio_ErrorSetCode(MA_INVALID_ARGS);
		return false;
	}

	if (restart && it->second.sound) {
		altsound_ma_sound_seek_to_pcm_frame(it->second.sound, 0);
	}

	if (it->second.sound) {
		altsound_ma_sound_set_volume(it->second.sound, it->second.volume);
		altsound_ma_sound_start(it->second.sound);
	}

	it->second.playing = true;
	it->second.paused = false;
	MiniAudio_ErrorSetCode(MA_SUCCESS);
	return true;
}

bool MiniAudio_ChannelPause(unsigned int hstream)
{
	if (hstream == MINIAUDIO_NO_STREAM) {
		MiniAudio_ErrorSetCode(MA_INVALID_ARGS);
		return false;
	}

	std::lock_guard<std::mutex> lock(g_streamMapMutex);
	auto it = g_streamMap.find(hstream);
	if (it == g_streamMap.end()) {
		MiniAudio_ErrorSetCode(MA_INVALID_ARGS);
		return false;
	}

	if (it->second.sound)
		altsound_ma_sound_stop(it->second.sound);

	it->second.paused = true;
	MiniAudio_ErrorSetCode(MA_SUCCESS);
	return true;
}

bool MiniAudio_ChannelStop(unsigned int hstream)
{
	if (hstream == MINIAUDIO_NO_STREAM) {
		MiniAudio_ErrorSetCode(MA_INVALID_ARGS);
		return false;
	}

	std::lock_guard<std::mutex> lock(g_streamMapMutex);
	auto it = g_streamMap.find(hstream);
	if (it == g_streamMap.end()) {
		MiniAudio_ErrorSetCode(MA_INVALID_ARGS);
		return false;
	}

	if (it->second.sound) {
		altsound_ma_sound_stop(it->second.sound);
		altsound_ma_sound_seek_to_pcm_frame(it->second.sound, 0);
	}

	it->second.playing = false;
	it->second.paused = false;
	MiniAudio_ErrorSetCode(MA_SUCCESS);
	return true;
}

bool MiniAudio_StreamFree(unsigned int hstream)
{
	if (hstream == MINIAUDIO_NO_STREAM) {
		MiniAudio_ErrorSetCode(MA_INVALID_ARGS);
		return false;
	}

	std::lock_guard<std::mutex> lock(g_streamMapMutex);
	auto it = g_streamMap.find(hstream);
	if (it == g_streamMap.end()) {
		MiniAudio_ErrorSetCode(MA_INVALID_ARGS);
		return false;
	}

	if (it->second.sound) {
		altsound_ma_sound_uninit(it->second.sound);
		delete it->second.sound;
	}

	if (it->second.decoder) {
		altsound_ma_decoder_uninit(it->second.decoder);
		delete it->second.decoder;
	}

	g_streamMap.erase(it);

	for (int i = 0; i < ALT_MAX_CHANNELS; ++i) {
		if (channel_stream[i] && channel_stream[i]->hstream == hstream) {
			delete channel_stream[i];
			channel_stream[i] = nullptr;
			break;
		}
	}

	MiniAudio_ErrorSetCode(MA_SUCCESS);
	return true;
}

unsigned int MiniAudio_ChannelIsActive(unsigned int hstream)
{
	if (hstream == MINIAUDIO_NO_STREAM) {
		MiniAudio_ErrorSetCode(MA_INVALID_ARGS);
		return MINIAUDIO_ACTIVE_STOPPED;
	}

	std::lock_guard<std::mutex> lock(g_streamMapMutex);
	auto it = g_streamMap.find(hstream);
	if (it != g_streamMap.end()) {
		const _internal_stream_data& internal = it->second;
		if (internal.paused) {
			MiniAudio_ErrorSetCode(MA_SUCCESS);
			return MINIAUDIO_ACTIVE_PAUSED;
		}
		else if (internal.playing) {
			MiniAudio_ErrorSetCode(MA_SUCCESS);
			return MINIAUDIO_ACTIVE_PLAYING;
		}
	}

	MiniAudio_ErrorSetCode(MA_SUCCESS);
	return MINIAUDIO_ACTIVE_STOPPED;
}
