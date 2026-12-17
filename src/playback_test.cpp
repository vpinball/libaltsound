// ---------------------------------------------------------------------------
// playback_test.cpp
//
// Automated playback tests for the altsound.csv format. Every test writes a
// small pack (altsound.csv + constant-level WAV samples) to a temporary
// folder, sends sound commands through the public API in real time and
// checks the mixed output that AltSound hands to the audio callback: with
// constant samples, the output level at any time is the sum of the playing
// samples times their volume, so which streams play (and how loud) can be
// read off the output.
//
// Usage: altsound_playback_test [test name ...]   (no names: all tests)
// Exit code 0 when all tests pass. Registered with CTest (ctest).
// ---------------------------------------------------------------------------
// license:BSD-3-Clause
// ---------------------------------------------------------------------------

#ifdef _WIN32
#define NOMINMAX
#endif

#include "altsound.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

static constexpr uint32_t RATE = 44100;
static constexpr float TOLERANCE = 0.012f;
// in the middle of a ramp: its start varies with the command timing (audio period, thread scheduling)
static constexpr float RAMP_TOLERANCE = 0.025f;

// ---------------------------------------------------------------------------
// Output capture
// ---------------------------------------------------------------------------

static std::mutex g_mutex;
static std::vector<float> g_out; // left channel of everything AltSound mixed

static void capture(const float* samples, size_t frameCount, uint32_t, uint32_t channels, void*)
{
	std::lock_guard<std::mutex> lock(g_mutex);
	for (size_t i = 0; i < frameCount; ++i)
		g_out.push_back(samples[i * channels]);
}

static size_t framesSoFar()
{
	std::lock_guard<std::mutex> lock(g_mutex);
	return g_out.size();
}

// mean output level from t0 to t1 seconds after the frame mark
static float level(size_t mark, double t0, double t1)
{
	std::lock_guard<std::mutex> lock(g_mutex);
	const size_t a = mark + static_cast<size_t>(t0 * RATE);
	const size_t b = std::min(g_out.size(), mark + static_cast<size_t>(t1 * RATE));
	if (b <= a)
		return NAN;
	double sum = 0.0;
	for (size_t i = a; i < b; ++i)
		sum += g_out[i];
	return static_cast<float>(sum / static_cast<double>(b - a));
}

// ---------------------------------------------------------------------------
// Pack helpers
// ---------------------------------------------------------------------------

static fs::path g_root; // <tmp>/altsound_playback_test, the "PinMAME" folder

// mono 16 bit WAV
static void writeWav(const fs::path& path, const std::vector<int16_t>& frames, uint32_t rate = RATE)
{
	std::ofstream f(path, std::ios::binary);
	auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
	auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
	const uint32_t bytes = static_cast<uint32_t>(frames.size() * 2);
	f.write("RIFF", 4); u32(36 + bytes); f.write("WAVE", 4);
	f.write("fmt ", 4); u32(16); u16(1); u16(1); u32(rate); u32(rate * 2); u16(2); u16(16);
	f.write("data", 4); u32(bytes);
	f.write(reinterpret_cast<const char*>(frames.data()), bytes);
}

// mono 16 bit WAV with a forward loop in a smpl chunk (end inclusive, as the spec says)
static void writeWavSmpl(const fs::path& path, const std::vector<int16_t>& frames, uint32_t rate,
                         uint32_t loop_start, uint32_t loop_end_inclusive)
{
	std::ofstream f(path, std::ios::binary);
	auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
	auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
	const uint32_t bytes = static_cast<uint32_t>(frames.size() * 2);
	f.write("RIFF", 4); u32(36 + bytes + 8 + 60); f.write("WAVE", 4);
	f.write("fmt ", 4); u32(16); u16(1); u16(1); u32(rate); u32(rate * 2); u16(2); u16(16);
	f.write("data", 4); u32(bytes);
	f.write(reinterpret_cast<const char*>(frames.data()), bytes);
	f.write("smpl", 4); u32(60);
	u32(0); u32(0); u32(1000000000u / rate); u32(60); u32(0); u32(0); u32(0); u32(1); u32(0);
	u32(0); u32(0); u32(loop_start); u32(loop_end_inclusive); u32(0); u32(0);
}

static std::vector<int16_t> constant(float value, double seconds, uint32_t rate = RATE)
{
	return std::vector<int16_t>(static_cast<size_t>(seconds * rate), static_cast<int16_t>(std::lround(value * 32767.0f)));
}

static std::vector<int16_t> concat(std::vector<int16_t> a, const std::vector<int16_t>& b)
{
	a.insert(a.end(), b.begin(), b.end());
	return a;
}

struct Pack {
	std::string game;
	fs::path dir;

	explicit Pack(const std::string& game_in) : game(game_in), dir(g_root / "altsound" / game_in)
	{
		fs::remove_all(dir);
		fs::create_directories(dir / "samples");
	}

	void sample(const std::string& name, const std::vector<int16_t>& frames, uint32_t rate = RATE) const
	{
		writeWav(dir / "samples" / name, frames, rate);
	}

	void csv(const std::string& content) const
	{
		std::ofstream(dir / "altsound.csv") << content;
	}

	// a G-Sound pack instead (g-sound.csv: ID,TYPE,GAIN,DUCKING_PROFILE,FNAME)
	void gsound(const std::string& content) const
	{
		std::ofstream(dir / "g-sound.csv") << content;
	}

	// sets a key of the altsound.ini that libaltsound wrote with its defaults (start the pack once first)
	void iniSet(const std::string& key, const std::string& value) const
	{
		std::ifstream in(dir / "altsound.ini");
		std::string text, line;
		while (std::getline(in, line))
			text += (line.rfind(key + " ", 0) == 0 || line.rfind(key + "=", 0) == 0 ? key + " = " + value : line) + "\n";
		in.close();
		std::ofstream(dir / "altsound.ini") << text;
	}
};

// starts AltSound for the pack (WPC DCS: two bytes per command)
static bool start(const Pack& pack)
{
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		g_out.clear();
	}
	if (!AltSoundInit(g_root.string(), pack.game, RATE, 2, 256))
		return false;
	AltSoundSetHardwareGen(ALTSOUND_HARDWARE_GEN_WPCDCS);
	AltSoundSetAudioCallback(capture, nullptr);
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	return true;
}

// sends a command, returns the output frame count at that moment
static size_t send(unsigned int cmd)
{
	const size_t mark = framesSoFar();
	AltSoundProcessCommand((cmd >> 8) & 0xFF, 0);
	AltSoundProcessCommand(cmd & 0xFF, 0);
	return mark;
}

static void wait(double seconds)
{
	std::this_thread::sleep_for(std::chrono::microseconds(static_cast<long long>(seconds * 1e6)));
}

// ---------------------------------------------------------------------------
// Checks
// ---------------------------------------------------------------------------

static int g_failures = 0;

static void expect(const char* what, size_t mark, double t0, double t1, float expected, float tolerance = TOLERANCE)
{
	// While nothing plays at all, miniaudio's node graph reads no frames and AltSound hands no
	// buffers to the callback: no output there is silence
	float got = level(mark, t0, t1);
	if (std::isnan(got) && expected == 0.0f)
		got = 0.0f;
	const bool ok = std::fabs(got - expected) <= tolerance;
	std::printf("  %-4s %-58s %6.3f (expected %6.3f)\n", ok ? "ok" : "FAIL", what, got, expected);
	if (!ok)
		++g_failures;
}

static const char* HEADER = "ID,CHANNEL,DUCK,GAIN,LOOP,STOP,NAME,FNAME";

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

// a classic pack without the optional columns plays as before
static void testClassic()
{
	Pack pack("classic");
	pack.sample("music.wav", constant(0.2f, 1.0));
	pack.sample("sfx.wav", constant(0.1f, 0.6));
	pack.csv(std::string(HEADER) + "\n"
		"0x0001,0,100,100,100,0,\"music\",\"samples/music.wav\"\n"
		"0x0010,-1,50,100,0,0,\"sfx ducks music to 50\",\"samples/sfx.wav\"\n");
	if (!start(pack))
		{ ++g_failures; return; }

	const size_t m = send(0x0001);
	wait(0.4);
	const size_t s = send(0x0010);
	wait(1.0);
	AltSoundShutdown();

	expect("music alone", m, 0.1, 0.35, 0.2f);
	expect("music ducked to 50 % + sfx", s, 0.1, 0.5, 0.2f * 0.5f + 0.1f);
	expect("music back after the sfx (loops past its end)", s, 0.75, 0.95, 0.2f);
}

// GROUP: a new sample of a group stops the group's playing sample
static void testGroups()
{
	Pack pack("groups");
	pack.sample("a.wav", constant(0.1f, 2.0));
	pack.sample("b.wav", constant(0.2f, 2.0));
	pack.sample("c.wav", constant(0.05f, 2.0));
	pack.csv(std::string(HEADER) + ",GROUP\n"
		"0x0010,-1,100,100,0,0,\"a in group 1\",\"samples/a.wav\",1\n"
		"0x0011,-1,100,100,0,0,\"b in group 1\",\"samples/b.wav\",1\n"
		"0x0012,-1,100,100,0,0,\"c without group\",\"samples/c.wav\",\n");
	if (!start(pack))
		{ ++g_failures; return; }

	const size_t m = send(0x0010);
	send(0x0012);
	wait(0.5);
	const size_t r = send(0x0011);
	wait(0.6);
	AltSoundShutdown();

	expect("a + c", m, 0.1, 0.4, 0.15f);
	expect("b replaced a, c plays on", r, 0.1, 0.5, 0.25f);
}

// Comment lines above the header, a header written as a comment ("#ID,..."), and a commented-out
// sample: the optional columns (GROUP) are still found by the header's names
static void testCommentedHeader()
{
	Pack pack("commented_header");
	pack.sample("a.wav", constant(0.1f, 2.0));
	pack.sample("b.wav", constant(0.2f, 2.0));
	pack.csv("# made by a tool\n"
		"\n"
		"#" + std::string(HEADER) + ",GROUP\n"
		"0x0010,-1,100,100,0,0,\"a in group 1\",\"samples/a.wav\",1\n"
		"  # 0x0011,-1,100,100,0,0,\"b turned off\",\"samples/b.wav\",\n"
		"0x0012,-1,100,100,0,0,\"b in group 1\",\"samples/b.wav\",1\n");
	if (!start(pack))
		{ ++g_failures; return; }

	const size_t m = send(0x0010);
	wait(0.5);
	const size_t r = send(0x0012);
	wait(0.6);
	const size_t off = send(0x0011);
	wait(0.4);
	AltSoundShutdown();

	expect("a", m, 0.1, 0.4, 0.1f);
	expect("b replaced a", r, 0.1, 0.5, 0.2f);
	expect("the commented-out sample plays nothing", off, 0.1, 0.3, 0.2f);
}

// STOPS and control rows (no sample)
static void testStops()
{
	Pack pack("stops");
	pack.sample("music.wav", constant(0.1f, 1.0));
	pack.sample("loop.wav", constant(0.2f, 1.0));
	pack.sample("sfxloop.wav", constant(0.05f, 1.0));
	pack.sample("sfx.wav", constant(0.3f, 3.0));
	pack.csv(std::string(HEADER) + ",STOPS,GROUP\n"
		"0x0001,0,100,100,100,0,\"music\",\"samples/music.wav\",,\n"
		"0x0002,1,100,100,100,0,\"jingle loop\",\"samples/loop.wav\",,\n"
		"0x0003,-1,100,100,100,0,\"sfx loop in group 2\",\"samples/sfxloop.wav\",,2\n"
		"0x0004,-1,100,100,0,0,\"sfx\",\"samples/sfx.wav\",,\n"
		"0x0020,-1,100,100,0,0,\"stops the jingle and group 2\",-,jingle|2,\n"
		"0x0021,-1,100,100,0,0,\"stops sfx\",,sfx,\n"
		"0x0022,-1,100,100,0,0,\"stops all\",,all,\n");
	if (!start(pack))
		{ ++g_failures; return; }

	const size_t m = send(0x0001);
	send(0x0002);
	send(0x0003);
	wait(0.4);
	const size_t a = send(0x0020);
	wait(0.4);
	const size_t b = send(0x0004);
	wait(0.4);
	const size_t c = send(0x0021);
	wait(0.4);
	send(0x0003);
	send(0x0002);
	wait(0.4);
	const size_t d = send(0x0022);
	wait(0.4);
	AltSoundShutdown();

	expect("music + jingle loop + sfx loop", m, 0.1, 0.35, 0.35f);
	expect("control row stopped the jingle and group 2", a, 0.1, 0.35, 0.1f);
	expect("music + sfx", b, 0.1, 0.35, 0.4f);
	expect("control row stopped the sfx", c, 0.1, 0.35, 0.1f);
	expect("control row stopped everything", d, 0.1, 0.35, 0.0f);
}

// LOOP_START / LOOP_END: the intro plays once, then the part between the loop points repeats
static void testLoopPoints()
{
	Pack pack("loop_points");
	// intro 0.3 s at 0.1, body 0.4 s at 0.2
	pack.sample("music.wav", concat(constant(0.1f, 0.3), constant(0.2f, 0.4)));
	// at 22050 Hz (the loop points are frames of the file): intro 0.2 s at 0.05, body 0.3 s at 0.15,
	// a tail of 0.3 s at 0.4 after LOOP_END that never plays
	pack.sample("loop.wav", concat(concat(constant(0.05f, 0.2, 22050), constant(0.15f, 0.3, 22050)),
		constant(0.4f, 0.3, 22050)), 22050);
	pack.csv(std::string(HEADER) + ",LOOP_START,LOOP_END\n"
		"0x0001,0,100,100,100,0,\"music with intro\",\"samples/music.wav\",13230,\n"
		"0x0002,1,100,100,100,0,\"loop with intro and tail\",\"samples/loop.wav\",4410,11025\n");
	if (!start(pack))
		{ ++g_failures; return; }

	const size_t m = send(0x0001);
	wait(1.6);
	const size_t j = send(0x0002);
	wait(1.6);
	AltSoundShutdown();

	expect("music intro", m, 0.05, 0.25, 0.1f);
	expect("music body", m, 0.35, 0.65, 0.2f);
	expect("music body again, no intro", m, 0.75, 1.05, 0.2f);
	expect("music body, third pass", m, 1.15, 1.45, 0.2f);
	expect("music + loop intro (22050 Hz file)", j, 0.03, 0.17, 0.2f + 0.05f);
	expect("music + loop body", j, 0.23, 0.47, 0.2f + 0.15f);
	expect("music + loop body again, no tail", j, 0.53, 1.5, 0.2f + 0.15f);
}

// use_loop_points = 1: loop points stored in the file (smpl chunk), and LOOP_START / LOOP_END of the
// row winning over them
static void testFileLoopPoints()
{
	Pack pack("file_loop_points");
	// at 22050 Hz: intro 0.2 s at 0.05, body 0.3 s at 0.15 (the smpl loop), tail 0.3 s at 0.4
	const auto frames = concat(concat(constant(0.05f, 0.2, 22050), constant(0.15f, 0.3, 22050)),
		constant(0.4f, 0.3, 22050));
	writeWavSmpl(pack.dir / "samples" / "loop.wav", frames, 22050, 4410, 11025 - 1);
	// row 1: the file's loop points; row 2: the same file, looping only its tail from the row's points
	pack.csv(std::string(HEADER) + ",LOOP_START,LOOP_END\n"
		"0x0001,0,100,100,100,0,\"smpl loop\",\"samples/loop.wav\",,\n"
		"0x0002,0,100,100,100,0,\"row loop over smpl\",\"samples/loop.wav\",11025,\n");
	if (!start(pack))
		{ ++g_failures; return; }
	AltSoundShutdown();
	pack.iniSet("use_loop_points", "1");
	if (!start(pack))
		{ ++g_failures; return; }

	const size_t a = send(0x0001);
	wait(1.6);
	const size_t b = send(0x0002);
	wait(1.6);
	AltSoundShutdown();

	expect("smpl intro", a, 0.03, 0.17, 0.05f);
	expect("smpl body", a, 0.23, 0.47, 0.15f);
	expect("smpl body again, no tail", a, 0.53, 1.5, 0.15f);
	expect("row loop: intro", b, 0.03, 0.17, 0.05f);
	expect("row loop: tail, not the smpl body", b, 0.53, 1.5, 0.4f);
}

// DUCKS, DUCK_ATTACK and DUCK_RELEASE: ramped ducking of the music and the jingle
static void testDuckingRamps()
{
	Pack pack("ducking_ramps");
	pack.sample("music.wav", constant(0.2f, 1.0));
	pack.sample("loop.wav", constant(0.1f, 1.0));
	pack.sample("speech.wav", constant(0.0f, 1.0)); // silent: only its ducking shows
	pack.csv(std::string(HEADER) + ",DUCKS,DUCK_ATTACK,DUCK_RELEASE\n"
		"0x0001,0,100,100,100,0,\"music\",\"samples/music.wav\",,,\n"
		"0x0002,1,100,100,100,0,\"jingle loop\",\"samples/loop.wav\",,,\n"
		"0x0010,-1,50,100,0,0,\"ducks music and jingle with ramps\",\"samples/speech.wav\",music|jingle,200,400\n"
		"0x0011,-1,50,100,0,0,\"ducks the music at once (classic)\",\"samples/speech.wav\",,,\n");
	if (!start(pack))
		{ ++g_failures; return; }

	send(0x0001);
	const size_t m = send(0x0002);
	wait(0.5);
	const size_t d = send(0x0010);
	wait(2.0);
	const size_t c = send(0x0011);
	wait(1.3);
	AltSoundShutdown();

	expect("music + jingle", m, 0.1, 0.45, 0.3f);
	expect("attack: halfway down after 100 ms", d, 0.08, 0.12, 0.3f - 0.15f * 0.5f, RAMP_TOLERANCE);
	expect("both ducked to 50 %", d, 0.3, 0.9, 0.15f);
	expect("release: halfway back 200 ms after the end", d, 1.18, 1.22, 0.15f + 0.15f * 0.5f, RAMP_TOLERANCE);
	expect("both back", d, 1.5, 1.9, 0.3f);
	expect("classic DUCK: music at once, jingle not ducked", c, 0.02, 0.9, 0.2f * 0.5f + 0.1f);
	expect("music back at once", c, 1.05, 1.25, 0.3f);
}

// DUCK_HOLD: the ducking ends after the hold time, while the sample still plays
static void testDuckHold()
{
	Pack pack("duck_hold");
	pack.sample("music.wav", constant(0.2f, 1.0));
	pack.sample("speech.wav", constant(0.0f, 1.5)); // silent: only its ducking shows
	pack.csv(std::string(HEADER) + ",DUCK_HOLD,DUCK_RELEASE\n"
		"0x0001,0,100,100,100,0,\"music\",\"samples/music.wav\",,\n"
		"0x0010,-1,25,100,0,0,\"ducks for 400 ms then releases over 400 ms\",\"samples/speech.wav\",400,400\n");
	if (!start(pack))
		{ ++g_failures; return; }

	send(0x0001);
	wait(0.3);
	const size_t d = send(0x0010);
	wait(1.2);
	AltSoundShutdown();

	expect("ducked to 25 %", d, 0.05, 0.35, 0.05f);
	expect("release: halfway back 200 ms after the hold", d, 0.58, 0.62, 0.05f + 0.15f * 0.5f, RAMP_TOLERANCE);
	expect("back to full while the sample still plays", d, 0.85, 1.15, 0.2f);
}

// stack_ducking = 1: overlapping ducks multiply, each one ramping with its own DUCK_ATTACK / DUCK_RELEASE
static void testStackDucking()
{
	Pack pack("stack_ducking");
	pack.sample("music.wav", constant(0.4f, 1.0));
	pack.sample("long.wav", constant(0.0f, 1.2));  // silent: only its ducking shows
	pack.sample("short.wav", constant(0.0f, 0.4));
	pack.csv(std::string(HEADER) + ",DUCK_ATTACK,DUCK_RELEASE\n"
		"0x0001,0,100,100,100,0,\"music\",\"samples/music.wav\",,\n"
		"0x0010,-1,50,100,0,0,\"ducks to 50 for 1.2 s\",\"samples/long.wav\",,\n"
		"0x0011,-1,50,100,0,0,\"ducks to 50 for 0.4 s with 200 ms ramps\",\"samples/short.wav\",200,200\n");
	if (!start(pack))
		{ ++g_failures; return; }

	// the classic rule first: the lowest one only
	send(0x0001);
	wait(0.3);
	const size_t a = send(0x0010);
	wait(0.3);
	send(0x0011);
	wait(1.2);
	AltSoundShutdown();
	// checked now: the next start clears the captured output
	expect("lowest only: one duck", a, 0.05, 0.25, 0.2f);
	expect("lowest only: two ducks, still 50 %", a, 0.55, 0.65, 0.2f);

	pack.iniSet("stack_ducking", "1");
	if (!start(pack))
		{ ++g_failures; return; }

	send(0x0001);
	wait(0.3);
	const size_t d = send(0x0010);
	wait(0.3);
	const size_t s = send(0x0011);
	wait(1.2);
	AltSoundShutdown();

	expect("one duck: 50 %", d, 0.05, 0.25, 0.2f);
	expect("attack of the second: halfway after 100 ms", s, 0.08, 0.12, 0.2f - 0.1f * 0.5f, RAMP_TOLERANCE);
	expect("two ducks: 50 % x 50 %", s, 0.25, 0.38, 0.1f);
	expect("release of the second: halfway 100 ms after its end", s, 0.48, 0.52, 0.1f + 0.1f * 0.5f, RAMP_TOLERANCE);
	expect("one duck left: 50 %", s, 0.7, 0.85, 0.2f);
	expect("the first ends: back at once", s, 1.0, 1.15, 0.4f);
}

// G-Sound with stack_ducking = 1: a callout and an SFX that both duck the music multiply
static void testGSoundStackDucking()
{
	Pack pack("gsound_stack_ducking");
	pack.sample("music.wav", constant(0.4f, 1.0));
	pack.sample("callout.wav", constant(0.0f, 0.8)); // silent: only its ducking shows
	pack.sample("sfx.wav", constant(0.0f, 0.8));
	// the default altsound.ini: callout profile 1 lowers the music to 50 %, SFX profile 1 too
	pack.gsound("ID,TYPE,GAIN,DUCKING_PROFILE,FNAME\n"
		"0x0001,music,100,0,samples/music.wav\n"
		"0x0010,callout,100,1,samples/callout.wav\n"
		"0x0011,sfx,100,1,samples/sfx.wav\n");
	if (!start(pack))
		{ ++g_failures; return; }

	send(0x0001);
	wait(0.3);
	send(0x0010);
	const size_t a = send(0x0011);
	wait(1.0);
	AltSoundShutdown();
	// checked now: the next start clears the captured output
	expect("lowest only: 50 %", a, 0.1, 0.6, 0.2f);

	pack.iniSet("stack_ducking", "1");
	if (!start(pack))
		{ ++g_failures; return; }

	send(0x0001);
	wait(0.3);
	send(0x0010);
	const size_t d = send(0x0011);
	wait(1.0);
	AltSoundShutdown();

	expect("stacked: 50 % x 50 %", d, 0.1, 0.6, 0.1f);
	expect("both ended: back to full", d, 0.9, 0.98, 0.4f);
}

// ---------------------------------------------------------------------------

int main(int argc, const char* argv[])
{
	g_root = fs::temp_directory_path() / "altsound_playback_test";
	fs::create_directories(g_root);
	AltSoundSetLogger(g_root.string(), ALTSOUND_LOG_LEVEL_ERROR, false);

	const std::vector<std::pair<std::string, std::function<void()>>> tests = {
		{ "classic", testClassic },
		{ "groups", testGroups },
		{ "commented_header", testCommentedHeader },
		{ "stops", testStops },
		{ "loop_points", testLoopPoints },
		{ "file_loop_points", testFileLoopPoints },
		{ "ducking_ramps", testDuckingRamps },
		{ "duck_hold", testDuckHold },
		{ "stack_ducking", testStackDucking },
		{ "gsound_stack_ducking", testGSoundStackDucking },
	};

	for (const auto& test : tests) {
		bool run = argc < 2;
		for (int i = 1; i < argc; ++i)
			run |= test.first == argv[i];
		if (!run)
			continue;
		std::printf("%s\n", test.first.c_str());
		test.second();
	}

	std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "PASSED", g_failures);
	return g_failures ? 1 : 0;
}
