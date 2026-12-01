// SDL2 implementation of ron::audio::Audio (platform/audio/audio.hpp): the port of the AVFoundation layer. WAV files are
// decoded with SDL_LoadWAV (PCM and ADPCM), converted to 44.1 kHz stereo float and mixed in the SDL audio callback.
// Behaviour (channels, JukeBox shuffle and cross-fades) follows platform/audio/audio.mm.
#include "audio.hpp"

#include <SDL.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace ron::audio {

namespace {

constexpr int kRate = 44100;

using Pcm = std::shared_ptr<const std::vector<float>>;  // interleaved stereo

Pcm load_wav(const std::string& path) {
	SDL_AudioSpec spec;
	Uint8* buf = nullptr;
	Uint32 len = 0;
	if (!SDL_LoadWAV(path.c_str(), &spec, &buf, &len)) {
		std::fprintf(stderr, "audio: %s: %s\n", path.c_str(), SDL_GetError());
		return nullptr;
	}
	SDL_AudioCVT cvt;
	if (SDL_BuildAudioCVT(&cvt, spec.format, spec.channels, spec.freq, AUDIO_F32SYS, 2, kRate) < 0) {
		SDL_FreeWAV(buf);
		return nullptr;
	}
	std::vector<Uint8> work(size_t(len) * size_t(std::max(cvt.len_mult, 1)) + 16);
	std::memcpy(work.data(), buf, len);
	SDL_FreeWAV(buf);
	cvt.buf = work.data();
	cvt.len = int(len);
	if (cvt.needed && SDL_ConvertAudio(&cvt) < 0) return nullptr;
	const size_t bytes = cvt.needed ? size_t(cvt.len_cvt) : size_t(len);
	auto out = std::make_shared<std::vector<float>>(bytes / sizeof(float));
	std::memcpy(out->data(), work.data(), out->size() * sizeof(float));
	return out;
}

struct Player {
	Pcm pcm;
	size_t pos = 0;  // in floats
	float volume = 1, target = 1, step = 0;  // linear fade per frame toward target
	bool playing() const { return pcm && pos < pcm->size(); }
	double duration_s() const { return pcm ? double(pcm->size()) / 2.0 / kRate : 0; }
	double time_s() const { return double(pos) / 2.0 / kRate; }
	void fade_to(float v, double ms) {
		target = v;
		const double frames = std::max(1.0, ms / 1000.0 * kRate);
		step = float((target - volume) / frames);
	}
};

}  // namespace

struct Audio::Impl {
	SDL_AudioDeviceID dev = 0;
	std::mutex mu;
	std::shared_ptr<Player> voice, music, fading;
	std::vector<std::shared_ptr<Player>> effects;
	std::map<std::string, Pcm> cache;

	static void callback(void* user, Uint8* stream, int len) {
		auto* self = static_cast<Impl*>(user);
		float* out = reinterpret_cast<float*>(stream);
		const size_t n = size_t(len) / sizeof(float);
		std::fill(out, out + n, 0.0f);
		std::lock_guard<std::mutex> lock(self->mu);
		auto mix = [&](Player* p) {
			if (!p || !p->playing()) return;
			const auto& d = *p->pcm;
			for (size_t i = 0; i + 1 < n && p->pos + 1 < d.size(); i += 2, p->pos += 2) {
				if (p->step != 0) {
					p->volume += p->step;
					if ((p->step > 0 && p->volume >= p->target) || (p->step < 0 && p->volume <= p->target)) p->volume = p->target, p->step = 0;
				}
				out[i] += d[p->pos] * p->volume;
				out[i + 1] += d[p->pos + 1] * p->volume;
			}
		};
		mix(self->voice.get());
		mix(self->music.get());
		mix(self->fading.get());
		for (auto& e : self->effects) mix(e.get());
		for (size_t i = 0; i < n; i++) out[i] = std::clamp(out[i], -1.0f, 1.0f);
	}

	std::shared_ptr<Player> make(const std::string& path, bool cache_data) {
		Pcm pcm;
		if (cache_data) {
			auto it = cache.find(path);
			if (it != cache.end()) pcm = it->second;
			else pcm = cache[path] = load_wav(path);
		} else {
			pcm = load_wav(path);
		}
		if (!pcm) return nullptr;
		auto p = std::make_shared<Player>();
		p->pcm = pcm;
		return p;
	}
};

static float env_volume(const char* name, float dflt) {
	const char* v = std::getenv(name);
	return v ? std::clamp(float(std::atof(v)), 0.0f, 1.0f) : dflt;
}

Audio::Audio() : impl_(std::make_unique<Impl>()) {
	muted_ = std::getenv("RON_MUTE") && std::atoi(std::getenv("RON_MUTE")) != 0;
	fx_vol_ = env_volume("RON_SFX_VOL", 1.0f);
	voice_vol_ = env_volume("RON_VOICE_VOL", 1.0f);
	music_vol_ = env_volume("RON_MUSIC_VOL", 0.6f);
	if (!SDL_WasInit(SDL_INIT_AUDIO)) SDL_InitSubSystem(SDL_INIT_AUDIO);
	SDL_AudioSpec want{}, have{};
	want.freq = kRate;
	want.format = AUDIO_F32SYS;
	want.channels = 2;
	want.samples = 1024;
	want.callback = &Impl::callback;
	want.userdata = impl_.get();
	impl_->dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
	if (!impl_->dev) {
		std::fprintf(stderr, "audio: no output device (%s)\n", SDL_GetError());
		muted_ = true;
	} else {
		SDL_PauseAudioDevice(impl_->dev, 0);
	}
}

Audio::~Audio() {
	if (impl_->dev) SDL_CloseAudioDevice(impl_->dev);
}

void Audio::set_volumes(float effects, float voice, float music) {
	std::lock_guard<std::mutex> lock(impl_->mu);
	fx_vol_ = effects, voice_vol_ = voice, music_vol_ = music;
	if (impl_->voice) impl_->voice->volume = impl_->voice->target = voice_vol_;
	if (impl_->music) impl_->music->volume = impl_->music->target = music_vol_;
}

bool Audio::play_voice(const std::string& abs_path) {
	stop_voice();
	if (muted_) return false;
	auto p = impl_->make(abs_path, false);
	if (!p) return false;
	p->volume = p->target = voice_vol_;
	std::lock_guard<std::mutex> lock(impl_->mu);
	impl_->voice = p;
	return true;
}

void Audio::stop_voice() {
	std::lock_guard<std::mutex> lock(impl_->mu);
	impl_->voice.reset();
}

bool Audio::voice_playing() const {
	std::lock_guard<std::mutex> lock(impl_->mu);
	return impl_->voice && impl_->voice->playing();
}

void Audio::play_effect(const std::string& abs_path, float volume) {
	if (muted_) return;
	auto p = impl_->make(abs_path, true);
	if (!p) return;
	p->volume = p->target = fx_vol_ * volume;
	std::lock_guard<std::mutex> lock(impl_->mu);
	auto& fx = impl_->effects;
	fx.erase(std::remove_if(fx.begin(), fx.end(), [](const std::shared_ptr<Player>& e) { return !e->playing(); }), fx.end());
	if (fx.size() > 16) return;
	fx.push_back(p);
}

void Audio::set_music(const std::map<std::string, std::vector<std::string>>& moods, const std::string& win, const std::string& lose) {
	moods_ = moods;
	win_ = win;
	lose_ = lose;
}

void Audio::start_track(const std::string& path, double fade_ms) {
	auto next = impl_->make(path, false);
	if (!next) return;
	std::lock_guard<std::mutex> lock(impl_->mu);
	impl_->fading.reset();
	if (impl_->music && impl_->music->playing() && fade_ms >= 10) {
		// JukeBox::play: the new track fades in while the old one fades out over min(5000 ms, its remaining time).
		impl_->fading = impl_->music;
		impl_->fading->fade_to(0, fade_ms);
		next->volume = 0;
		next->fade_to(music_vol_, fade_ms);
	} else {
		next->volume = next->target = music_vol_;
	}
	impl_->music = next;
	track_ = path;
	track_started_ = now_;
}

void Audio::shuffle(bool force) {
	if (muted_ || !music_on_ || special_) return;
	auto it = moods_.find(next_mood_);
	if (it == moods_.end() || it->second.empty()) return;
	const auto& list = it->second;
	mood_ = next_mood_;
	std::string pick;
	for (int tries = 0; tries < 8; tries++) {
		rng_ = rng_ * 1103515245u + 12345u;
		pick = list[(rng_ >> 16) % list.size()];
		if (list.size() < 2 || pick != track_) break;
	}
	double fade = 0;
	{
		std::lock_guard<std::mutex> lock(impl_->mu);
		if (impl_->music && impl_->music->playing()) {
			fade = std::min(5000.0, (impl_->music->duration_s() - impl_->music->time_s()) * 1000.0);
			if (!force) return;
		}
	}
	start_track(pick, fade);
}

void Audio::music_start() {
	if (std::getenv("RON_NO_MUSIC")) return;
	music_on_ = true;
	srand(unsigned(now_));
	rng_ ^= unsigned(std::rand());
	shuffle(true);
}

void Audio::set_music_mood(const std::string& mood) {
	if (mood == next_mood_ && mood == mood_) return;
	next_mood_ = mood;
	if (now_ - track_started_ > 29999) shuffle(true);
}

void Audio::music_win() {
	special_ = true;
	if (!win_.empty() && !muted_) start_track(win_, 0);
}

void Audio::music_lose() {
	special_ = true;
	if (!lose_.empty() && !muted_) start_track(lose_, 0);
}

void Audio::update(double now_ms) {
	now_ = now_ms;
	bool playing = false;
	{
		std::lock_guard<std::mutex> lock(impl_->mu);
		if (impl_->fading && (!impl_->fading->playing() || (impl_->fading->volume <= 0.001f && impl_->fading->step == 0)))
			impl_->fading.reset();
		playing = impl_->music && impl_->music->playing();
	}
	if (!music_on_ || special_ || muted_) return;
	if (!playing) {
		if (track_ended_ < track_started_) track_ended_ = now_;
		if (now_ - track_ended_ >= 1000) shuffle(true);  // JukeBox::timing
	}
}

}  // namespace ron::audio
