# Onyx Audio Design

Status: Phase 1 design, 2026-12-01. Refines `docs/Architecture.md` (authoritative, cited as Arch §x) and
`docs/Roadmap.md` and never contradicts them; any change they need becomes a `docs/Decisions.md` entry. Built in
Phase 8: WP 8.0 freezes the headers, 8.3 implements them, 8.4 adds commands and the play loop. Import-time decode
validation belongs to Design/Assets.md (its A14). Facts cite Sim §4 and D14–D15 and miniaudio 0.11.26 as
`miniaudio.h:<line>` (under `.cache/research/miniaudio/`).

## 1. Responsibilities and non-goals

| Part | Responsibility |
|---|---|
| `Onyx/Audio` (may include Core, Platform and Asset; miniaudio only in its `.cpp` files and `Internal/`, Arch §4) | `AudioEngine`: the process-wide `ma_engine`, its three modes, the offline pump and PCM capture. `AudioWorld`: voices, one-shots, listener, audio clock and clip cache. `AudioVFS`: miniaudio's file access over the Onyx VFS. No ECS types (Arch D10) |
| `Runtime/Systems/AudioSystem` | The bridge: maps each `AudioSource` to a voice, picks the listener, supplies poses and velocities, removes voices at flushes, offers the source services that Runtime's session-scoped `ScriptAudio` adapter forwards to (Design/Scripting.md §11.1, Runtime.md §7; Arch D86), and feeds `audio.get_state`; it implements no script interface |
| `Vendor/Integration/MiniaudioImpl.c` | The one miniaudio + stb_vorbis translation unit (Dependencies §5–§6) |

**Non-goals (Arch §1):** buses and effects (no `ma_sound_group`, reverb or filters), edit-mode preview, cones, HRTF, a
limiter, recording, device selection, audio that survives a scene switch, and clip reload during play.

## 2. Decisions

| # | Decision | Rationale |
|---|---|---|
| A1 | One C translation unit, `MiniaudioImpl.c`, compiled with the pinned stb_vorbis v1.25 and `MA_NO_MP3` (PUBLIC on `OnyxMiniaudio`; Arch D42: clips are WAV, OGG Vorbis and FLAC). miniaudio's own CMake is not used; linking follows Dependencies §5 | Reproducible build (Sim D14); verified warning-free on GCC 16 and Clang 23 (Sim §4); no untested decoder ships |
| A2 | Fixed format: 48 kHz, stereo, f32, one listener. Onyx owns the `ma_context`, the `ma_resource_manager` (decodes to f32 at 48 kHz) and the `ma_engine` | The same frame arithmetic in every mode, and only one rate to test |
| A3 | Three modes, chosen once per process (§5.1). Device falls back to Null with a warning. Null runs in real time and is silent. Offline uses `noDevice` and a `NO_THREADING` resource manager, pumped in step 7 | Arch §6, §14; Sim §4, D15 |
| A4 | Script-visible voice state (state, position, end) comes only from the **Onyx audio clock**, which step 7 advances by the frame delta. It never depends on `ma_engine` time, the device or end callbacks | `ma_engine` time stalls when nothing plays (Sim §4). One rule makes the GUI editor's `play.step`, which runs on a device engine, match Offline runs, as Arch §14 requires |
| A5 | Onyx decodes non-stream clips itself (`ma_decoder` through AudioVFS) into a per-world PCM cache, read by voices through `ma_audio_buffer_ref`. Stream clips use the resource manager's `STREAM` path | The resource manager caches decoded files under a 32-bit name hash alone (`miniaudio.h:69685`), so two paths could collide. Streams are never cached |
| A6 | Every clip byte reaches miniaudio through `AudioVFS`, an `ma_vfs` over the Onyx VFS, opened at `AudioClipAsset::DataPath` (Design/Assets.md §7) | Loose projects and paks behave alike. Stream reads run on miniaudio's job thread (`:72161`), which the VFS's thread-safe positional reads allow (Design/Core.md §3.2); streams never load whole files |
| A7 | The offline pump renders 480-frame chunks and drains the resource-manager job queue before each chunk | `NO_THREADING` runs jobs only inside blocking waits (`:70097-70108`). Page refills are only queued (`:72458`), so without the drain a stream goes silent after its two 1 s pages |
| A8 | The miniaudio listener stays fixed at the origin, facing −Z with +Y up. Onyx sends emitters in listener space: positions and velocities transformed by the inverse listener pose | `ma_engine_listener_set_world_up` is a non-atomic store (`:52217`), and the look-at falls back to +X when looking straight up or down (`:53169-53181`). Listener space is exact for every orientation |
| A9 | Emitter and listener speeds are clamped to 171.65 m/s, half the speed of sound | `ma_doppler_pitch` divides by c − v after clamping v to c (`:51920-51923`), so a teleport would give infinite pitch. The clamp keeps Doppler within [1/3, 3] |
| A10 | At most one `AudioWorld` exists per engine | v1 runs one runtime scene at a time (Arch §1), so the clock, the pump and the master volume each have one owner |
| A11 | Audio uses the unscaled frame delta; `Time.SetTimeScale` does not affect it | A device plays in real time, and Offline must behave the same |
| A12 | Master volume is per runtime session. It starts at `ProjectSettings.Audio.MasterVolume`, scripts can set it, and it survives scene switches. The output volume (player user setting or editor preference) multiplies it and is invisible to scripts | `GetMasterVolume` stays deterministic, and preferences stay outside the simulation |
| A13 | A clip that cannot be resolved, cannot be decoded or is unsuitable logs one warning per clip per world and gets no voice. Non-finite input is ignored, with one warning per voice | Arch §7, Q2 |

## 3. Files and lifetimes

Files under `Onyx/Source/Onyx/`: `Audio/{AudioTypes.h, AudioEngine, AudioWorld, AudioVFS}`,
`Audio/Internal/Miniaudio.h` (includes `<miniaudio.h>`; only `Audio/*.cpp` and Audio unit tests may include it, Arch
D28; WP 8.3 owns it), `Audio/AudioClipProbe.{h,cpp}` (`ProbeAudioClip`, header frozen by WP 3.0, implemented by WP 3.2
for import validation, Assets.md A14) and `Runtime/Systems/AudioSystem`. `ProbeAudioClip` returns `CookedClipInfo`
(`Asset/CookedFormats.h`), which the importer writes unchanged as the `.oxclip` product (Assets.md §3.3, §4).

| Object | Created | Destroyed | Owner |
|---|---|---|---|
| `AudioEngine` | At application startup, in the §5.1 mode | At shutdown, after the last world | `Application`, which passes it through `RuntimeServices` |
| `AudioWorld` | With the `SceneRuntime` and at each scene switch | At step 8, at play stop, or when the player exits | `AudioSystem` |
| Voice; PCM cache entry | When an active source with a clip enters the runtime (§7 hooks), or by `PlayOneShot`; a cache entry with its clip's first non-stream voice | At a flush that removes the source, when the clip changes, or with the world | `AudioWorld` |

## 4. Public interfaces

### 4.1 `AudioTypes.h`, `AudioEngine.h`

```cpp
namespace Onyx {

	enum class AudioMode { Device = 0, Null, Offline };
	enum class VoiceState { Stopped = 0, Playing, Paused };
	using VoiceHandle = uint64_t; // Slot index (low 32 bits) + generation (high 32 bits); 0 = null; never reused

	struct VoiceSettings // AudioSourceComponent without Clip and PlayOnStart (Arch §10.3); AudioWorld clamps it
	{
		float Volume = 1.0f;       // Linear gain, 0–4
		float Pitch = 1.0f;        // 0.1–4
		bool Loop = false;
		bool Spatial = true;       // false = MA_SOUND_FLAG_NO_SPATIALIZATION
		float MinDistance = 1.0f;  // m, > 0
		float MaxDistance = 50.0f; // m, >= MinDistance; equal disables attenuation
		float Rolloff = 1.0f;      // 0–10, inverse-distance-clamped model
		bool operator==(const VoiceSettings&) const = default;
	};

	struct VoiceInfo // Logical state only, never read back from miniaudio, so identical in every mode
	{
		UUID Owner;                        // The AudioSource entity; null for one-shots
		AssetHandle Clip;
		VoiceState State = VoiceState::Stopped;
		double Time = 0.0;                 // Logical position, s
		float Gain = 1.0f;                 // Volume × distance attenuation (no master or output volume)
		std::optional<glm::vec3> Position; // World space; empty when not spatial
		bool OneShot = false;
	};

	struct PcmCapture // Interleaved stereo f32 at 48 kHz, exactly as the Offline pump rendered it
	{
		std::vector<float> Samples;
		uint64_t DroppedFrames = 0;                   // Rendered beyond the capture limit
		uint64_t ComputeHash() const;                 // FNV-1a 64 over the little-endian f32 bytes
		double ComputeEnergy(uint32_t channel) const; // Sum of squares; 0 = left, 1 = right
	};

	struct AudioEngineSpecification
	{
		AudioMode Mode = AudioMode::Device;
		bool FailDeviceForTesting = false; // Forces the device attempt to fail, so tests exercise the Null fallback
	};

	// The process-wide miniaudio engine (A2). Main thread only, including creation and destruction.
	class AudioEngine
	{
	public:
		static constexpr uint32_t SampleRate = 48000;
		static constexpr uint32_t Channels = 2;

		// Returns Internal only if even the null backend fails. vfs must outlive the engine, and its mounts change only
		// while no AudioWorld exists (no stream is open).
		static Result<Scope<AudioEngine>> Create(const AudioEngineSpecification& specification,
			const VirtualFileSystem& vfs);
		~AudioEngine();                            // Asserts that no AudioWorld is alive
		AudioMode GetMode() const;                 // Null after a Device fallback
		const std::string& GetBackendName() const; // "PulseAudio", "WASAPI", "Core Audio", "Null"; "None" offline
		void SetOutputVolume(float volume);        // 0–1; multiplies the world's master volume
		float GetOutputVolume() const;
		void BeginCapture(uint64_t maxFrames = 60ull * SampleRate); // Offline only (asserted)
		PcmCapture EndCapture();
	private:
		void RenderOffline(uint64_t frames); // §5.3; called by AudioWorld::Update

		Scope<AudioEngineData> m_Data; // Context, resource manager, engine, AudioVFS (defined in Audio/Internal)
		AudioWorld* m_World = nullptr; // Non-owning; at most one (A10)

		friend class AudioWorld;
	};

}
```

### 4.2 `AudioWorld.h`, `AudioVFS.h`, `Runtime/Systems/AudioSystem.h`

```cpp
namespace Onyx {

	// Voices, one-shots, listener and audio clock of one runtime scene (Arch D10; A10). Main thread only. Play, Pause
	// and Stop change the logical state at once; Update applies them to miniaudio in frame step 7 (§6.1).
	class AudioWorld
	{
	public:
		static constexpr uint32_t MaxOneShots = 32;
		static constexpr float MaxSpeed = 171.65f;         // m/s (A9)
		static constexpr double MaxDecodedSeconds = 300.0; // Longer non-stream clips are refused: set Stream

		AudioWorld(AudioEngine& engine, float masterVolume);
		~AudioWorld(); // Uninitializes every sound (closing its streams), then frees cached PCM

		// AudioClipAsset = {DataPath, Stream, LengthFrames} (Design/Assets.md §7; the length drives the clock, Arch D59).
		// Errors: NotFound or IOError (unreadable), ParseError (undecodable), Unsupported (recorded length 0, or a
		// non-stream clip too long); logged once per clip per world.
		Result<VoiceHandle> CreateVoice(AssetHandle clip, const AudioClipAsset& asset, const VoiceSettings& settings,
			UUID owner);
		void DestroyVoice(VoiceHandle voice);
		void SetSettings(VoiceHandle voice, const VoiceSettings& settings);
		void SetEmitter(VoiceHandle voice, const glm::vec3& position, const glm::vec3& velocity); // World space
		void Play(VoiceHandle voice);  // Paused: resume at the logical position. Stopped or Playing: start at 0
		void Pause(VoiceHandle voice); // Playing only; keeps the position
		void Stop(VoiceHandle voice);  // Rewinds to 0
		VoiceInfo GetInfo(VoiceHandle voice) const;
		void PlayOneShot(AssetHandle clip, const AudioClipAsset& asset, const std::optional<glm::vec3>& position,
			float volume); // §6.3
		std::vector<VoiceInfo> GetOneShots() const; // Playing one-shots, in start order
		// World space, +X right, +Y up, -Z forward (Arch §13.1); orthonormalized with Gram-Schmidt on forward (§6.3)
		void SetListener(const glm::vec3& position, const glm::vec3& forward, const glm::vec3& up,
			const glm::vec3& velocity);
		void SetMasterVolume(float volume); // 0–1
		float GetMasterVolume() const;
		// Device/Null: holds miniaudio output (ma_sound_stop) and re-seeks to the logical position on resume.
		// Offline: no effect. Never touches logical state: transitions and the clock advance in every Update, paused or
		// not (§6.1).
		void SetPaused(bool paused);
		void Update(Timestep frameDelta); // Frame step 7 (§6.1)
		uint64_t GetClock() const;        // PCM frames at 48 kHz since creation
	};

	enum class AudioVFSOrigin { Start = 0, Current, End };

	// One open file: a VFSFile (Design/Core.md §3.2) plus its cursor; used by one thread at a time; never throws.
	class AudioVFSFile
	{
	public:
		size_t Read(std::span<std::byte> destination);    // 0 at end of file
		bool Seek(int64_t offset, AudioVFSOrigin origin); // false outside [0, size]; the cursor is kept
		uint64_t Tell() const;
		uint64_t GetSize() const;
	};

	// The ma_vfs miniaudio reads through: open, read, seek, tell, info and close over the Onyx VFS, whose positional
	// reads are thread-safe. The callback table lives in AudioVFS.cpp and refuses writes and wide-character opens.
	class AudioVFS
	{
	public:
		explicit AudioVFS(const VirtualFileSystem& vfs);
		Result<Scope<AudioVFSFile>> Open(std::string_view path) const; // VFS path; NotFound if absent
	};

	// Runtime/Systems/AudioSystem.h: bridges one runtime Scene to its AudioWorld (Arch D10). Owned by SceneRuntime:
	// rebuilt on each scene switch, destroyed at step 8 and at play stop. Scripts reach it only through Runtime's
	// session-scoped ScriptAudio adapter (Runtime.md §7, §8; Arch D86), which outlives switches and guards teardown.
	class AudioSystem
	{
	public:
		AudioSystem(Scene& scene, AudioEngine& engine, AssetManager& assets, float masterVolume);

		// Hooks called by SceneRuntime (§7).
		void OnRuntimeStart();               // Voices for active sources in scene order, before any OnCreate
		void OnSourceAdded(Entity entity);   // At once: CreateEntity, AddComponent, Instantiate; flush: reactivation
		void OnSourceWritten(Entity entity); // From ScriptHost::OnComponentWritten: Clip rebind, settings
		void OnSourceRemoved(UUID entity);   // At a flush (Arch §5): destroyed, AudioSource removed, deactivated
		void Update(std::span<const PresentationPose> poses, Timestep frameDelta); // Step 7 (§7); Renderer.md §16
		void SetPaused(bool paused);

		// Source services for the ScriptAudio adapter (Design/Scripting.md §11.1); actions are ignored without a voice.
		void ApplySourceAction(Entity entity, ScriptAudioAction action);
		bool IsPlaying(Entity entity) const; // Includes a queued Play
		void PlayOneShot(AssetHandle clip, const std::optional<glm::vec3>& position, float volume);
		float GetMasterVolume() const;
		void SetMasterVolume(float volume);

		AudioStateReport GetState() const; // Reflected result of audio.get_state (§8)
	};

}
```

## 5. Engine

### 5.1 Mode selection

| Process | Mode |
|---|---|
| `OnyxEditor` with a GUI; `OnyxPlayer` with a window | Device. Edit mode has no world, so it is silent. GUI `play.step` keeps this engine (a process-wide engine cannot switch modes under a live world): stepping is silent, because the world's miniaudio output is paused, and deterministic by A4, because pausing never holds a logical transition or the clock (§6.1) |
| `OnyxEditor` headless (`--headless --rpc-stdio`, `serve`, `run`, the in-process `mcp` engine; `call` hosts no engine); `OnyxPlayer --headless` (Arch §12.2, §15) | Offline |
| `OnyxUnitTests`, `OnyxEditorTests` | Offline; Null only in the fallback and thread tests. No test opens a real device |
| `OnyxGPUTests`, `OnyxGoldenTests` | No engine, except the cases that run a full `EditorApplication` (GUI smoke test, GUI-editor parity, Editor.md §16): they set `ApplicationSpecification::AudioDevice = false`, so `Application` creates an Offline engine. No test opens a real device |

### 5.2 Opening

**Device:** `ma_context_init` over the enabled backends minus `ma_backend_null`; a threaded resource manager (1 job
thread, f32 at 48 kHz, `pVFS` = AudioVFS); `ma_engine_init {pContext, pResourceManager, 48000, 2 channels, 1 listener}`.
Any failure releases what was created, logs one warning (`Audio: no output device (<ma_result_description>);
continuing silently with the null backend`) and retries with `ma_context_init({ ma_backend_null })` as Null.
**Offline:** resource manager `{jobThreadCount 0, NO_THREADING, f32 at 48 kHz, pVFS}`, `ma_engine_init {noDevice,
48000, 2}`, backend "None". **Every mode:** listener 0 is set once (origin, facing −Z, +Y up); engine volume = output ×
master. Device notifications store an atomic that `Update` reads: `stopped` logs one warning and audio stays silent (v1
never reopens a device; scripts are unaffected, A4), `rerouted` logs at Info.

### 5.3 Clock frames and the offline pump

Each `Update` computes `exact = frameDelta × 48000 + remainder`, `frames = floor(exact)` and keeps the remainder (all in
doubles): 800 frames per 1/60 s frame, and exactly 48,000 for 144 frames of 1/144 s. This is the brief's
`round(dt × 48000)` without drift. `RenderOffline(frames)` loops until no frames remain: drain the jobs
(`ma_resource_manager_process_next_job` until `MA_NO_DATA_AVAILABLE`), then `ma_engine_read_pcm_frames` for
`min(remaining, 480)` frames, appending them to an active capture (`DroppedFrames` past its limit). A stream job queued
mid-chunk silences at most the rest of that 10 ms chunk (`MA_BUSY` until it runs). One thread and a fixed order give
bit-identical PCM across runs (Sim D15).

## 6. Voices

### 6.1 Logical state and step 7

| Event | Logical effect (immediate) | miniaudio, in step 7 |
|---|---|---|
| `Play` from Stopped / Paused | Playing at 0 / at the kept position | Seek to the logical position, then `ma_sound_start` |
| `Play` while Playing | Restart at 0 | Seek to 0 |
| `Pause` while Playing / `Stop` | Paused, position kept / Stopped at 0 | `ma_sound_stop` |
| End of clip reached, Loop off / Loop on | Stopped at 0 / position wraps | Nothing. miniaudio ends the sound itself, so a tail stretched by Doppler is not cut |

**`AudioWorld::Update` order:** (1) apply each voice's net logical transition, always (Pause then Play does nothing);
while the world is paused in Device or Null mode only the miniaudio side waits: `ma_sound_start` is deferred to the
resume, which seeks each Playing voice to its logical position first, so `IsPlaying`, positions and ends match an
unpaused or Offline run exactly (Arch D36, §14 GUI parity); (2) advance the clock by the §5.3 frames, paused or not,
each Playing voice by `frames × Pitch` source frames at 48 kHz (Doppler excluded), then end or wrap it; (3) read the end
flags; (4) Offline only: `RenderOffline`. Seek-then-start always plays from the requested frame: `ma_sound_start`
rewinds a sound at its end (`miniaudio.h:79031`) and the mixer applies a pending seek before reading (`:77171`). Nothing
logical reads miniaudio's progress, so identical calls and deltas give identical states in every mode; Offline audio
follows them to within the resampler latency. **End flags** (Arch §5, §6): each sound's `noexcept` end callback only
sets an atomic in its slot, which `Update` swaps. They report audible completion only (the one-shot pool prefers
finished slots) and never change a logical state.

### 6.2 Settings mapping

All of these are atomic setters (checked in `miniaudio.h`) called on the main thread.

| Setting | miniaudio |
|---|---|
| `Clip` | Non-stream: Onyx decode (§6.4) into an `ma_audio_buffer_ref`, then `ma_sound_init_from_data_source`. `Stream`: `ma_sound_init_ex {pFilePath = DataPath, STREAM, plus LOOPING when Loop is set}`, read through AudioVFS |
| `Volume`, `Pitch` | `ma_sound_set_volume`, `ma_sound_set_pitch`. miniaudio ignores pitch ≤ 0; Onyx clamps to 0.1–4 |
| `Loop` | `ma_sound_set_looping`. A playing stream also re-seeks to its logical position: pages decoded up to 1 s ahead keep the old flag (`miniaudio.h:72321`), and seeking re-decodes them (`:72591`) |
| `Spatial` | `MA_SOUND_FLAG_NO_SPATIALIZATION` at init. Later changes go through `ma_sound_set_spatialization_enabled`, which sets the same atomic (`:76848`, `:79192`) |
| `MinDistance`, `MaxDistance`, `Rolloff` | Setters with `ma_attenuation_model_inverse`: gain = Min / (Min + Rolloff × (clamp(d, Min, Max) − Min)), or 1 when Min ≥ Max (`:51863`). Doppler factor stays 1 (the default) |

### 6.3 Listener space and one-shots

**Listener space.** `SetListener` builds `f = normalize(forward)`, `u = normalize(up − (up·f) f)`, `r = f × u`. An
emitter at `p` (`d = p − position`) goes to miniaudio as `(d·r, d·u, −d·f)`; velocities are rotated the same way, and
the listener's goes to `ma_engine_listener_set_velocity`. Speeds are clamped to `MaxSpeed`. A non-finite position,
velocity or basis keeps the previous value and warns once per voice. Guideline: mono 48 kHz clips for spatial sources.

**One-shots.** A request takes an idle slot, preferring one whose end flag is set, then the lowest index. With all 32
busy, it steals the oldest (lowest start clock, then request sequence); the stolen one ends at once and its sound is
re-initialized, so stealing is deterministic. Pitch 1, no loop, volume 0–4; spatial only when a position is given
(distances 1/50, rolloff 1, zero velocity).

### 6.4 Clips

On first use in a world, a **non-stream** clip is decoded on the main thread with `ma_decoder_init_vfs` (AudioVFS at
`DataPath`; f32, native channels, 48 kHz) to the end into the PCM cache. Each voice owns its `ma_audio_buffer_ref`
cursor, and clips over 300 s (115 MB stereo) are refused with "set Stream". A **stream** voice owns a resource-manager
decoder with two 1 s pages (Sim §4) that reads `DataPath` through AudioVFS on the job thread. **Lengths** (Arch D59)
come from `AudioClipAsset::LengthFrames`, the length in 48 kHz frames that import recorded from `ProbeAudioClip`'s full
decode (the `.oxclip` product, Assets.md §4), for every clip and mode; the clock ends or wraps voices by it and never
calls `ma_sound_get_length_in_pcm_frames`. That call would return 0 for every Vorbis stream: `ma_decoder_init_vfs`
runs stb_vorbis in push mode, whose length is unknown (`miniaudio.h:66248-66250`, documented at `:10095`), and the
resource manager stores that 0 as the stream's total length (`:73478-73490`). Only a recorded length of 0 is refused
(one warning, no voice). `ProbeAudioClip` returns `ParseError` for a truncated or empty clip, so WP 3.2 and WP 8.3 agree
on what a complete clip is: a WAV whose data chunk declares more bytes than the file holds, or that decodes to fewer
frames than declared; a FLAC whose non-zero STREAMINFO total exceeds the decoded frames, or, with a total of 0, that
fails to decode before its end; an Ogg Vorbis stream whose last page lacks the end-of-stream flag, or that fails to
decode before it; and a clip without frames. For a FLAC total of 0, miniaudio reports no early end: its FLAC decoder
ends a stream at a cut or damaged frame without an error, and it skips a frame that fails its CRC and decodes on
(`miniaudio.h:88650-88669`). So `ProbeAudioClip` finds such a stream's last frame itself: the last offset where a valid
frame header starts (sync code, header CRC-8, and codes consistent with STREAMINFO) and from which the CRC-16 to the
end of the file matches. Walking back from the end with the reverse CRC-16 (x^-1 is 0xC002 for the FLAC polynomial)
checks each candidate offset in O(1). The decoded frames have to reach that frame's last sample. A total-0 stream with
a skipped frame thus falls short and is `ParseError`, as a stream with a total is (a damaged last frame fails its own
footer), and so is a complete total-0 stream that trailing bytes follow, such as an appended ID3v1 tag; WP 3.2 tests
both (docs/Decisions.md, 3.amend-5, Q-h and Q-t; WP 3.2, U-c).

**Containers.** `ProbeAudioClip` picks the container by its magic and reads the container's own structure before it
decodes, since miniaudio's decoders clamp or skip what they cannot read, and it decodes each container with its own
decoder forced: a WAV is little-endian RIFF/WAVE only (RIFX, RF64 and Wave64 are `ParseError`), with every chunk up to
and including the data chunk inside the file; an Ogg file holds one logical stream of whole pages with valid CRCs, the
beginning-of-stream flag on the first page only, the end-of-stream flag on the last page only, gap-free sequence
numbers and no bytes after the last page, and its decoded frames must reach the last page's granule position, so a
stream cut from a live one, whose granule positions start at an offset, is refused as short; a FLAC stream may follow
ID3v2 tags, as dr_flac reads it. Any other data, MP3 included, is `ParseError` "no decoder accepts the data" (Arch
D42). A synthetic MS ADPCM WAV, whose fact chunk declares its length, proves the declared-length check for WAV
(docs/Decisions.md, WP 3.2, U-d). Clip edits during play do not affect the running world.

## 7. `AudioSystem` bridge

**Voices follow sources eagerly**, so calls through the `ScriptAudio` adapter see them at once and `IsPlaying` can stay
`const`:

| Event (hook) | Action |
|---|---|
| Runtime start (`OnRuntimeStart`, scene order, before any `OnCreate`, like Physics.md's bodies); `CreateEntity`, `AddComponent`, `Instantiate` (`OnSourceAdded`, at once); reactivation (`OnSourceAdded`, at its flush) | For each active source with a `Clip`: `AssetManager::Get<AudioClipAsset>`, `CreateVoice` (a failure warns once per clip per world: no voice); `PlayOnStart` → Play |
| Script field write (`OnSourceWritten`); every step 7 for all sources (covers automation writes) | `Clip` changed → new voice, Stopped (`PlayOnStart` does not apply); settings changed → `SetSettings`; active source still without a voice → created as above |
| Destroy, `AudioSource` removal, deactivation (`OnSourceRemoved`, at the flush, Arch §5) | `DestroyVoice`; the sound stops at once |
| `Clip` null, or entity inactive | No voice: actions are ignored and `IsPlaying` is false (Scripting.md §9) |

**Step 7** (Arch §5): (1) **listener** = the first active `AudioListener` in scene order, else the first active
`Primary` camera (Scene.md `FindFirstActive`, `FindPrimaryCamera`), else the origin facing −Z (logged once at Info); its
pose is the presentation world transform (`GetPresentationWorld` over the frame's `PresentationPose`s, children of
interpolated parents follow, as in Renderer.md §16): −Z and +Y columns, scale and mirroring ignored; velocity =
Δposition / `frameDelta`, 0 on the first frame and when the listener entity changes; (2) **sources** in scene order: the
reconcile above, then the emitter from the presentation position, velocity computed the same way; (3)
`AudioWorld::Update(frameDelta)`. Voices are kept in creation order; the UUID-to-index map serves lookups only and is
never iterated (Arch §14). `PlaySession` pause and resume call `SetPaused`; Simulate mode uses the same listener rule.
Step 8 destroys the system after the `OnDestroy` calls, and the runtime passes the master volume on (A12).

## 8. Data formats

**Components** (Arch §10.3, canonical JSON):
```json
"AudioListener": {},
"AudioSource": { "Clip": "3f2a9c0d11e4b7a8", "Loop": true, "MaxDistance": 40, "MinDistance": 2, "Pitch": 1,
	"PlayOnStart": true, "Rolloff": 1, "Spatial": false, "Volume": 0.8 }
```

**Clip import setting** (`.meta`, schema in Design/Assets.md): `"Stream": false` by default; `true` for music and
ambience longer than ~10 s, required above 300 s. **Project:** `"Audio": { "MasterVolume": 1 }` (0–1), the volume each
runtime starts at. **Player:** the user setting `OutputVolume` (0–1, `UserSettings`, Runtime.md §11.3; the same name
as `EditorPreferences.OutputVolume`) goes only to `SetOutputVolume` and never replaces `Audio.MasterVolume` (Arch D58).

**`audio.get_state`** (Read, any mode, no params): voices in scene order, then one-shots in start order; the framework
adds the root `State` (Arch §12.1).
```json
{ "Clock": 96000, "Engine": { "Backend": "None", "Mode": "Offline", "OutputVolume": 1 },
  "Listener": { "Entity": "7c1e0f4a92b3d551", "Forward": [0, 0, -1], "Position": [0, 1.7, 5] },
  "MasterVolume": 1, "Paused": false,
  "Voices": [ { "Clip": "3f2a9c0d11e4b7a8", "Entity": "a19d33e0c4f27b6e", "Gain": 0.25, "OneShot": false,
                "PlayState": "Playing", "Position": [3, 0, 0], "Time": 1.5 },
              { "Clip": "5b0c7e21a9d4f310", "Entity": null, "Gain": 0.8, "OneShot": true,
                "PlayState": "Playing", "Position": null, "Time": 0.2 } ] }
```

`PlayState` (`Stopped`, `Playing`, `Paused`) carries the brief's "playing" without clashing with the root `State`. In
edit mode: `Clock` 0, `Listener` null, no voices, `MasterVolume` = project value. **PCM hash:** FNV-1a 64 as 16
lowercase hex characters, e.g. `040ac182801aab7f` (Sim §4); comparable only within one environment (Arch §14, D94).

## 9. Invariants

1. miniaudio types and includes appear only in `Audio/*.cpp` and `Audio/Internal/`. Every miniaudio call runs on the
   main thread, except the mixing, callbacks and VFS reads that miniaudio runs itself.
2. Script-visible state (`VoiceState`, `Time`, `Gain`, one-shots, master volume) depends only on calls, settings, poses
   and frame deltas, so it is identical in every mode. In Offline mode, rendered frames equal clock frames.
3. At most one world per engine, none in edit mode; a voice belongs to exactly one source or one one-shot slot; while a
   world exists the VFS is never remounted (Design/Core.md §3.2).
4. Every value passed to miniaudio is finite and in range. The miniaudio listener never moves.
5. A sound is uninitialized before its slot or PCM is released (`ma_sound_uninit` detaches the node first; stream
   uninit waits for its free job, which closes its file). A destroyed world leaves no sounds, no open VFS files and
   engine volume = output volume.

## 10. Threading

| Thread | Audio work | Rule |
|---|---|---|
| Main | Every `AudioEngine`, `AudioWorld` and `AudioSystem` call; sound init and uninit; non-stream decoding; the Offline pump and its job drain | Asserted in Debug |
| miniaudio device (Device, Null) | Mixing, end callbacks, device notifications | Callbacks are `noexcept` and only store atomics |
| miniaudio job (Device, Null) | Stream load, page, seek and free jobs, which read through AudioVFS | Only `VFSFile` positional reads (thread-safe, Design/Core.md §5); each open file is used by one job at a time; never `AssetManager` |
| Any thread | miniaudio log callback | Warning and above goes to the thread-safe `Onyx` logger (Arch §6); the rest is dropped |

## 11. Error handling

| Condition | Behaviour |
|---|---|
| No output device; device lost | Null mode, or silence, with one warning. The clock and scripts are unaffected |
| Null backend fails as well | `Create` returns `Internal`, which is a startup failure (exit 3) |
| Clip that fails to load, unreadable or undecodable, a clip whose recorded length is 0, or a non-stream clip over 300 s | One warning per clip per world, naming the path and the decoder's reason. No voice is created and calls do nothing |
| Non-finite pose, velocity or setting / out-of-range setting from C++ | Ignored with one warning per voice and kind / clamped |
| Lua argument of the wrong type, NaN, out of range (master volume outside 0–1, one-shot volume outside 0–4), or an asset that is not an AudioClip | The binding raises a Lua error (Arch §11.4, Scripting.md §9.0, §9.6) |
| Allocation failure in a VFS callback (`std::nothrow`) | Returns `MA_OUT_OF_MEMORY`; the voice fails like an undecodable clip |

## 12. Exposure to the editor, Lua and automation

| Surface | Contract |
|---|---|
| Lua `AudioSource:Play()`, `:Pause()`, `:Stop()`, `:IsPlaying()` (via Runtime's `ScriptAudio` adapter) | As in §6.1 and Scripting.md §9: no-ops without a voice (no clip, inactive entity). `IsPlaying` includes a queued Play and follows the clock, so it may turn false while a Doppler tail is still audible |
| Lua `Audio.PlayOneShot(clip[, position[, volume]])` | `clip` is a handle, path or `Asset` that must be an AudioClip (Arch §11.3). With a `Vec3` position the sound is 3D; with `nil` it is 2D. `volume` defaults to 1 (0–4). Returns nothing. The sound outlives its caller but not a scene switch |
| Lua `Audio.GetMasterVolume()` / `SetMasterVolume(v)`; `AudioSource` fields | Volume range 0–1, per session (A12). A field write reaches the voice through `OnSourceWritten`; a `Clip` change stops and rebinds the source. Time scale never applies (A11) |
| Editor (Phase 11) | `TypeInfo` inspectors: an `AudioClip`-only picker for `Clip`, distances in metres. No preview. Play and Simulate are audible. The editor's volume preference calls `SetOutputVolume` |
| Automation | `audio.get_state` (§8), `asset.import`, `asset.set_import_settings {Stream}`, `project.set_settings` (`Audio.MasterVolume`). Headless play is always Offline |

## 13. Platform notes

| Platform | Notes |
|---|---|
| Linux | Backends are loaded with dlopen: PulseAudio (served by PipeWire on Ubuntu 24.04), ALSA and JACK. No build dependencies; links `Threads::Threads ${CMAKE_DL_LIBS} m`. Containers without a sound server fall back to Null |
| Windows | WASAPI; nothing to link; `/MT` (D20). `ma_context_init` calls `CoInitializeEx(MTA)` on the main thread (`miniaudio.h:43155`) and uninitializes it only if that call succeeded (`:43078`). If native dialogs need STA, Platform initializes COM before `AudioEngine::Create` |
| macOS | `MA_NO_RUNTIME_LINKING` plus the CoreFoundation, CoreAudio and AudioToolbox frameworks (notarization, `miniaudio.h:478-500`). Playback only, so there is no microphone prompt. PCM hashes differ per architecture in a universal build |
| All | miniaudio only ever sees VFS paths, through AudioVFS, never OS paths. 48 kHz engine; miniaudio converts to the device rate. No latency compensation |

## 14. Tests

Unit tests live in `Tests/Unit/Audio/` (label `unit`, `TEST_SUITE("Audio")`; the `AudioSystem` bridge included, Arch
§16.1). Clips are WAV tones that `OnyxTestSupport` generates and mounts in a memory VFS (Core.md `MountMemory`), plus
the OGG and FLAC fixtures of `Vendor/MiniaudioTestData/` (`data/48000-stereo.ogg`, `data/16-44100-stereo.flac`;
public domain, from the pinned miniaudio archive, Dependencies §3). No test opens a real device.

| Test cases | Proves |
|---|---|
| `AudioEngine: Offline mode reports Offline and backend None`; `AudioEngine: a failed device attempt falls back to Null with one warning`; `AudioEngine: Null mode plays, steps and stops a looping stream` | **Roadmap 8: null fallback works**; device and job threads under TSan |
| `AudioVFS: open, read, seek, tell and info match the file on directory, pak and memory mounts`; `AudioVFS: unknown paths fail with NotFound`; `AudioVFS: two streams of one clip read in parallel` | VFS bridge (TSan) |
| `AudioWorld: every supported clip format decodes and streams` (generated WAV tones and the OGG Vorbis and FLAC fixtures of `MiniaudioTestData`); `AudioWorld: truncated and garbage clips fail with one warning` | Decoders, stb_vorbis, robustness (ASan) |
| `AudioWorld: an OGG stream through AudioVFS ends, loops and resumes by its recorded length` (`48000-stereo.ogg` imported with `Stream`: `IsPlaying` turns false on the frame its recorded length passes; with `Loop` it wraps there; Pause then Play resumes at the kept position) | Arch D59: push-mode Vorbis reports no length |
| `AudioWorld: the offline PCM hash is identical in two runs`; `AudioWorld: a source at +X has a left/right energy ratio above 10` | **Roadmap 8** (Sim D15; the research probe measured 29) |
| `AudioWorld: listener yaw and roll are honoured, and a straight-down listener still pans`; `AudioWorld: inverse-distance gain matches the formula, and Min equal to Max disables it`; `AudioWorld: a non-spatial mono voice renders identical channels` | A8, §6.2 |
| `AudioWorld: IsPlaying ends on the frame the position passes length / Pitch`; `AudioWorld: the state sequence is identical in Offline and Null modes` | **Roadmap 8: IsPlaying is deterministic** (A4) |
| `AudioWorld: Pause keeps the position, Play resumes, Play while playing restarts, Stop rewinds`; `AudioWorld: SetPaused holds voices and resume seeks them to the clock`; `AudioWorld: logical states, IsPlaying and the clock are identical with SetPaused(true) and without it` (the GUI `play.step` parity of Arch D36) | §6.1, §4.2 |
| `AudioWorld: a looping stream plays 5 s with no silent 10 ms window`; `AudioWorld: toggling Loop on a playing stream keeps both ends together` | **Roadmap 8: a looping stream plays** (A7) |
| `AudioWorld: the 33rd one-shot steals the oldest, in request order`; `AudioWorld: 144 updates of 1/144 s render exactly 48,000 frames`; `AudioWorld: master and output volume scale energy by their squared product` | §6.3, §5.3, A12 |
| `AudioWorld: missing, undecodable and zero-length clips warn once and create no voice`; `AudioWorld: non-finite emitter data is ignored once, and speeds are clamped`; `AudioWorld: destruction leaves no sound, PCM or open VFS file` | A9, A13, invariant 5 |
| `AudioSystem: PlayOnStart sources are playing before the first OnCreate, in scene order`; `AudioSystem: an instantiated prefab's PlayOnStart source is playing when Instantiate returns`; `AudioSystem: the listener is the first active AudioListener, else the primary camera, else the origin` | §7 |
| `AudioSystem: destroy, removal and deactivation stop the voice at the flush`; `AudioSystem: a Clip write stops and rebinds at once, and an automation write is picked up at step 7`; `AudioSystem: velocities come from presentation pose deltas`; `AudioSystem: a scene switch tears down voices and keeps the master volume` | Arch §5 flush, §7, A12 |

**Integration (WP 8.4).** `AudioCommands: audio.get_state lists voices in scene order, then one-shots, and is empty in
edit mode`. `PlaySession: play.step StateHash is identical with Null and Offline engines` proves GUI parity without a
GUI. Scenario `Tests/Scenarios/Play/AudioState.jsonl`: `play.start {Seed: 7, Paused: true}` → `play.step {Frames: 30}`
→ expect `Voices[0].PlayState == "Playing"` and `Time == 0.5`. The Parity suite compares the headless editor with
`OnyxPlayer --headless` on a scene with `PlayOnStart` sources.

**Feature Test (Phases 9–10).** `Tests/FeatureTest/Assets/Tests/AudioTests.lua` cases (Scripting.md §18):
Play/Pause/Stop/IsPlaying follow the clock; a looping source plays
past its length; 2D and 3D one-shots; master volume; changing `Clip` stops; an inactive entity is silent. They write and
read every `AudioSource` field, using Onyx-authored WAV tones committed with their `.meta`. **Other:** Null-mode cases
run under TSan at the Phase 8 gate; there are no GPU or golden audio tests.

## 15. Open risks and dependencies on other designs

| Item | Resolution |
|---|---|
| TSan instruments miniaudio and may report races inside its own threads | Triage in WP 8.3. A suppression names only third-party code and cites a known-issue file `KI-8.3-<n>` naming the suppressed miniaudio function (Arch §3.2, D67, Testing.md F11) |
| Test fixtures | Resolved (WP 1.5): OGG and FLAC fixtures are the public-domain `data/48000-stereo.ogg` and `data/16-44100-stereo.flac` of the pinned miniaudio archive, vendored as `Vendor/MiniaudioTestData` (Distribution `Test`); no redistributable MP3 fixture exists, so v1 drops MP3 (Arch D42) |
| Windows COM: `ma_context_init` calls `CoInitializeEx(COINIT_MULTITHREADED)` on the main thread (`miniaudio.h:43155`) | v1 has no native file dialogs (Editor.md §1) and `ShowErrorDialog`'s `MessageBoxW` works in any apartment, so no STA requirement exists; miniaudio tolerates `RPC_E_CHANGED_MODE` (`:43078`) if one ever appears. The Null-mode fallback and thread cases of the Audio `unit` tests call `ma_context_init({ ma_backend_null })`, which runs this `CoInitializeEx` on the test's main thread (`:43403` → `:43155`), so the `windows` and `windows-min` jobs exercise the COM path from the Phase 8 gate (Arch D108); only opening a real WASAPI device stays a review item |
| Device mode drifts after a hitch longer than the 0.25 s clamp; Doppler is not part of the clock | Logical state is unaffected, and resume re-seeks. Documented in the Lua docs |
| A clip's first use decodes it on the main thread (Arch §9.3), and mixer cost has not been measured | Measure 128 spatial voices (`Tests/Perf/Audio/`, WP 8.3); the orchestrator records the result in `docs/Performance.md` at the Phase 8 gate |
| Windows (COM, WASAPI) and macOS (CoreAudio) cannot be tested here | The `windows`, `windows-min` and `macos` CI jobs run the Audio `unit` tests (Offline and Null) from the Phase 8 gate (Arch D108); a failure is fixed at that gate or recorded in a `KI-8-<n>` file that the user accepts as `NotVerified`. No test opens a real device (§14; CI runners have none), so device opening and playback on WASAPI and CoreAudio stay review items |
| miniaudio 0.12 changes its API | Stay pinned to 0.11.26; any bump reruns this test list (Dependencies §7) |
| A seek in a Vorbis stream (Play after Pause, a `Loop` toggle) re-decodes from the start of the file, because push-mode stb_vorbis cannot seek directly | Logical state is unaffected (A4); the audible resume of a long OGG stream lags by the decode time, which WP 8.3 measures for a 5-minute file (`Tests/Perf/Audio/`) and the orchestrator records in `docs/Performance.md` at the Phase 8 gate; WAV and FLAC streams seek directly |
| Contracts with other designs | Reconciled by WP 1.5: `AudioClipAsset {DataPath, Stream, LengthFrames}` (Assets.md §7), thread-safe `VirtualFileSystem` reads (Core.md §3.2, Arch §6), `OnComponentWritten` (Scripting.md §11.1) and Runtime's `ScriptAudio` adapter over the §4.2 source services (Arch D86, revision round 2), `PresentationPose` and `GetPresentationWorld` (Renderer.md §16), `Audio.MasterVolume` as the master volume each runtime starts with (Scene.md §9). Runtime.md calls the four `AudioSystem` hooks (§7), passes the engine in `RuntimeServices` and carries the master volume across switches; Assets.md's importer warns for non-stream clips over 300 s and records every clip's length in its `.oxclip` product (Arch D59), refusing a length of 0; Automation.md's `audio.get_state` is §8 |
