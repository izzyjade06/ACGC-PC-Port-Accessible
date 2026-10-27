# jaudio_NES engine map for optional per-source HRTF (Steam Audio)

Repo: `C:/Users/<user>/ACGC-PC-Port`. All paths below are relative to it unless absolute. No repo files were modified.

## TL;DR

* All game audio on PC comes from the **N64-style "NEOS" engine** (the MM/OoT "synthesis.c" engine, renamed `Nas_*`) that runs on the **audio producer thread** and is rendered by the software RSP `rspsim.c`. The GC DSP engine (`dspproc.c`/`dspdriver.c`/`jammain_2.c`) is not used on PC: `MixDsp()` returns a zeroed buffer (`src/static/jaudio_NES/internal/dspbuf.c:61-70`).
* The engine **synthesizes internally at a nominal 48000 Hz** (`NA_SPEC_CONFIG._00 = 0xbb80`, `audioconst.c:8`): **4 updates per audio frame x 200 samples per update** (`memory.c:970-975`). The final `A_INTERLEAVE` command resamples each 200-sample update down to **140 stereo samples at 32 kHz** (`rspsim.c:389`, `JAC_FRAMESAMPLES>>2`), giving **560 stereo frames (1120 s16) per audio frame** (`rate.c:6-7`). So the true internal rate is 200/140*32000 = **45714 Hz**.
* Every voice's **mono, pre-pan, pre-volume signal sits in DMEM at `DMEM_TEMP = 0x380`** (200 s16) right before `Nas_Synth_Envelope()` (`driver.c:1232`). Pan and volume are applied only by the `A_ENVMIXER` command (`rspsim.c:455-574`), which writes dry L/R to `0x900`/`0xAA0` and wet (reverb send) L/R to `0xC40`/`0xDE0`.
* **No 3D position reaches the engine.** `sAdo_*` (`src/audio.c`) turns a world `xyz_t` into `(u16 angle, f32 distance)` relative to the camera **mic position**. `Na_*` (`game64.c_inc`) reduces that to `u8 pan` (`angle2pan`) + `f32 volume` (`distance2vol`) and sends them as per-**subtrack** port commands. The engine only knows (group, subtrack) pan/vol.
* A voice (`channel`) maps back to its source through `channel->playback_ch.current_parent_note` (or `previous_parent_note` while releasing) -> `note->sub_track` -> (`group`, `subtrack_idx`), and from there to the game-side slot tables (`sou_trg_se[]`, `sou_lev_se[]` <-> `sou_lev_ongen_data[]` <-> `sou_ongen_entry[]`, rhythm buffers, melody history).
* The angle is a **world-space azimuth around the mic** (0 = +Z/south/toward the default camera, 0x4000 = +X/east/right, 0x8000 = -Z/north/ahead). `angle2pan` folds front and back onto the same pan, so the original game can't tell front from back. HRTF can, if it gets the angle (or the world position) and not just the pan.
* **Recommended design:**
  1. Game thread: compute a listener-relative direction per positional subtrack (from the world pos when we have it, otherwise from the angle; correct for camera yaw). Send it as a **new port opcode** next to the existing `SET_PAN`.
  2. Audio thread: tag each voice with its source id (`commonch._18`, set in `Nas_EntryTrack`). In `Nas_SynthMain`, for spatialized voices, emit a PC-only **TAP** Acmd that copies `DMEM_TEMP`, and route the ENVMIXER dry outputs to a **sink** (wet/reverb send unchanged). Before `aInterleave2`, emit a PC-only **MIX** Acmd: rspsim then runs `iplBinauralEffectApply` per tapped voice (frameSize 200, ~48 kHz) and adds the result into DMEM L/R.
  3. The existing INTERLEAVE resampler takes the result to 32 kHz, and it reaches `AIInitDMA` unchanged.
* **Opt-in as the user asked:** `hrtf = 0` by default in `settings.ini`. `phonon.dll` is loaded with `LoadLibrary` only when the option is on. When it's off, the Acmd stream is byte-identical to today's.
* **Pre-existing bug to fix or verify first:** `pc/src/pc_stubs.c:59` `OSGetSoundMode()` returns 0 (= `OS_SOUND_MODE_MONO`). As a result `sAdo_SetOutMode()` (`src/audio.c:143-151`) forces `Na_SetOutMode(1)` -> `AG.sound_mode = SOUND_OUTPUT_MONO`. It is called from the player-select / restart NPC scripts (`ac_npc_p_sel.c:101-108`, `ac_npc_p_sel2.c:139`, `ac_npc_restart.c:121`, `ac_npc_rtc.c:116`). In MONO mode, `Nas_smzSetParam` uses fixed 0.707/0.707 gains, so **all stereo panning is probably lost on PC today.**

---

## 1. Full per-frame pipeline

### 1.0 Threads and rates

| Stage | Thread | Rate |
|---|---|---|
| `graph_audio_gameframe` -> `sAdo_GameFrame` -> `Na_GameFrame` (`src/graph.c:310-327`, `src/audio.c:45-48`) | game thread | 60 Hz ticks (`graph_dt_60hz_ticks`) |
| `sAdo_*` positional calls from actors and furniture (`src/audio.c`) | game thread | per actor update |
| `pc_audio_producer_func` -> `pc_audio_process_frame` (`pc/src/pc_audio.c:38-49`, `audiothread.c:92-109`) | "AudioProducer" SDL thread | whenever ring fill < `AUDIO_PRODUCE_THRESHOLD = 4480` s16 (`pc_audio.c:23`). One call = one audio frame = 560 stereo samples at 32 kHz = 17.5 ms (about 57.1 Hz) |
| `pc_audio_callback` (`pc_audio.c:63-92`) | SDL device thread | reads the SPSC ring (32768 s16) |

### 1.1 Game side: game frame -> port commands

1. Actors call `sAdo_OngenPos`, `sAdo_OngenTrgStart`, `sAdo_PlyWalkSe`, `sAdo_SysTrgStart`, and so on (`include/audio.h:55-157`, `src/audio.c`). Positional wrappers call `sAdo_Calc_MicPosition_common` (`src/audio.c:16-35`) to get `(fcalc = distance, scalc = angle)`, then call `Na_*`.
2. `Na_*` (`src/static/jaudio_NES/game/game64.c_inc`, included by `game64.c`) maintain game-side slot tables and emit `NA_COMMAND_AUDIO_*` macros (`include/jaudio_NES/audiocommon.h:940-975`). These call `Nap_SetF32/S32/S8/U16` -> `Nap_PortSet` (`sub_sys.c:221-234`), which writes `AG.audio_port_cmds[write_pos & 2047]` (`audiostruct.h:959`).
3. `Na_GameFrame()` (`game64.c_inc:1811-1862`) runs once per tick: `Sou_BGMVolMove`, the SE fades, `Sou_TrgEndCheck`, `Sou_TrgMake` x6, `Sou_VoiceMake` x2, `Sou_LevSet`+`Sou_LevMake` x6, `Sou_ChimeMake`, `Sou_Ongen_Lev_Cont`, `Sou_Insect_Lev_Cont`, `Sou_Ongen_Lev_Prog` x4, and the special routines. It ends with `Nap_SendStart()` (`game64.c_inc:1855`; `sub_sys.c:268-288`), which posts `(read_pos<<16 | write_pos)` into `AG.thread_cmd_proc_mq` through `Z_osSendMesg`. That call is mutex protected (`os.c:46-72`).

### 1.2 Audio side: DAC update -> NEOS task -> rspsim -> AIInitDMA

```
pc_audio_process_frame()                         audiothread.c:92-109
  (DSP intcount loop: DspFrameEnd/UpdateDSP)     no-op work on PC
  Jac_UpdateDAC()                                aictrl.c:278-300
    AIInitDMA(use_rsp_madep, DAC_SIZE*2)         aictrl.c:285 -> pc_audio.c:117-145 (master_volume, ring write)
    Jac_VframeWork()                             aictrl.c:230-276
      mixedTrack = MixDsp(DAC_SIZE/2)            dspbuf.c:119 -> zeroed on PC (dspbuf.c:61-70)
      Jac_bcopy(mixedTrack, dac[dacp])           aictrl.c:242 (PC: already interleaved)
      MixInterleaveTrack(dac[dacp], .., MixCpu)  aictrl.c:194-218, 258-260 (mixmode set at neosthread.c:97)
        MixCpu() -> CpubufProcess(MIX)           cpubuf.c:118, 55-111
          CpubufProcess(FRAME_END)               cpubuf.c:38-54
            Neos_Update(dsp_buf[write])          neosthread.c:30-63
              CreateAudioTask(pc_task_buf[cur], tmp_buf, 560, 0)   neosthread.c:35 -> sub_sys.c:682-745
                Nap_AudioPortProcess(msg)        sub_sys.c:731-733, 329-356 (apply game commands)
                Nas_smzAudioFrame(...)           sub_sys.c:741 -> driver.c:171-210
              RspStart2(pc_task_buf[prev], ...)  neosthread.c:39 -> rspsim.c:45-60 (executes PREVIOUS frame's Acmds)
              Jac_bcopy(tmp_buf, dst, 2240 B)    neosthread.c:41
    StreamMain()                                 aictrl.c:295 (AI streaming; stubbed AI on PC)
```

Important: on PC the Acmd list built for audio frame N is **executed one call later** (`neosthread.c:34-44`, double buffer `pc_task_buf[2][1600]`, `neosthread.c:26`). Any per-voice side data attached to commands must be double-buffered the same way.

### 1.3 Sequencer -> channel (voice) state, per update

`Nas_smzAudioFrame` (`driver.c:171-210`):

```c
for (i = AG.audio_params.updates_per_frame; i > 0; i--) {   // 4 updates
    Nas_MySeqMain(i - 1);                                     // track.c:2120-2140
    __Nas_PushDrvReg(AG.audio_params.updates_per_frame - i);  // driver.c:150-169 (snapshot commonch per update)
}
...
for (i = AG.audio_params.updates_per_frame; i > 0; i--) {
    chunkLen = AG.audio_params.num_samples_per_update;        // 200
    ... Nas_CpuFX(...) reverb bookkeeping ...
    cmdP = Nas_DriveRsp(aiBufP, chunkLen, cmdP, AG.audio_params.updates_per_frame - i);
    aiBufP += (JAC_FRAMESAMPLES >> 1) & ~1;                   // 280 s16 = 140 stereo out samples
}
```

* `Nas_MySeqMain` (`track.c:2120-2140`) does `Nas_GroupSeq(grp)` (`track.c:1793`) -> `Nas_SubSeq(subtrack)` (`track.c:1211`) -> note scripts (`Nas_NoteSeq` `track.c:543`, `__SetNote` `track.c:1032`, `__SetChannel` `track.c:603`). Then `Nas_MainCtrl(grp)` (`effect.c:81`) -> `__Nas_CallWaveProcess_Sub` (`effect.c:15-79`) propagates subtrack volume/pan/freq into each note (`subtrack->pan = new_pan * pan_channel_weight`, `effect.c:30-32`; `note_pan = (subtrack->pan + note->pan*(128-weight))>>7`, `effect.c:72`). Last comes `Nas_UpdateChannel()` (`channel.c:177-354`).
* Voice allocation: `Nas_AllocationOnRequest` (`channel.c:935-997`) -> `Nas_EntryTrack(chan, note)` (`channel.c:813-859`). That sets `playback_ch.current_parent_note = n`, calls `Nas_StartVoice` (which resets `common_ch = NA_SVCINIT_TABLE[0]`, `channel.c:157`), sets `stereo_headset_effects = subtrack->stereo_effects` (`channel.c:857`) and `reverb_idx` (`channel.c:858`).
* On release, `__Nas_Release_Channel_Main` (`channel.c:537-647`) copies the note's params into `playback_ch.params` and sets `previous_parent_note = current; current_parent_note = NA_NO_NOTE` (`channel.c:624-625`).
* `Nas_UpdateChannel` -> `Nas_smzSetParam(chan, &param)` (`channel.c:18-124`) turns velocity/pan into `commonch.target_volume_left/right`, haas delays, strong flags, reverb, filter and surround (details in section 2).

### 1.4 Command-list generation (the synthesis.c equivalent): `driver.c`

`Nas_DriveRsp(aiBuf, 200, cmd, updateIndex)` (`driver.c:541-657`):

* Builds `noteIndices[]` from enabled `AG.common_channel[update*N + i]`, grouped by reverb index (`driver.c:552-575`).
* `aClearBuffer(DMEM_LEFT_CH, DMEM_2CH_SIZE)` clears dry L+R (`driver.c:577`).
* Per reverb: `Nas_LoadAuxBuffer`, then mix wet into dry `aMix(..., reverb->volume, DMEM_WET_LEFT_CH, DMEM_LEFT_CH)`, then decay, cross-mix and sub-delay (`driver.c:580-611`). Then the voices on that reverb, then `Nas_DelayFilter`/`Nas_SaveAuxBuffer` (`driver.c:623-637`).
* Voices with no reverb (`driver.c:640-645`): `Nas_SynthMain(...)`.
* `aInterleave2(cmd++, DMEM_TEMP, DMEM_LEFT_CH, DMEM_RIGHT_CH, size)` (`driver.c:648`). `NA_DACOUT_CALLBACK` hook (`driver.c:650-652`, NULL). `aSaveBuffer2(cmd++, aiBuf, DMEM_TEMP, JAC_FRAMESAMPLES)` (`driver.c:654`, 560 bytes = 140 stereo s16 pairs).

`Nas_SynthMain(chan_id, common, driver, samples, samples_per_update, cmd, update_idx)` (`driver.c:659-1244`):

| Step | Lines | Acmds | DMEM |
|---|---|---|---|
| init on `needs_init` (volumes 0 or target, haas 0, reverb) | 726-751 | - | - |
| ADPCM codebook | 815-837 | `aLoadADPCM` | book buffer |
| fetch compressed data | 962-1008 | `aLoadCache` | `0x900 - chunk` |
| decode ADPCM / small ADPCM / PCM8 | 1028-1054 | `aSetBuffer`+`aADPCMdec` / `Nas_PCM8dec` | to `DMEM_UNCOMPRESSED_NOTE 0x540` |
| loop / finish handling | 1093-1108 | `aClearBuffer` | |
| two-part halfcut (pitch > 2) | 1111-1143 | `aHalfCut` | `0x380+32` |
| **RESAMPLE to output pitch** | 1157-1158 -> 1287-1296 | `aSetBuffer` + `aResample(final_resample_state)` | **mono -> `DMEM_TEMP 0x380`, `size = 200*2` bytes** |
| noise (book_ofs) | 1161-1163 | `aNoiseFilter` (encoded as SPNOOP, ignored by rspsim) | |
| gain | 1166-1173 | `Nas_DistFilter` (**no-op in rspsim**, `rspsim.c:394-395`) | |
| velocity convolution | 1176-1181 | `aLoadBuffer2(..,0x800,..)` + `aUnkCmd3` (**no-op**, `rspsim.c:314-315`) | `0x800` |
| FIR filter | 1184-1188 | `aFirLoadTable` + `aFirFilter(DMEM_TEMP)` | in place |
| comb filter | 1192-1209 | DMEMMove/Load/Save/Mix | `0x720` scratch |
| haas side selection | 1212-1218 | - | |
| Dolby surround (never active on PC, see 2.4) | 1221-1227 -> 1246-1285 | | `0x480`,`0x580` |
| **ENVELOPE: pan + volume + reverb send** | 1232 -> 1299-1397 | `aSetEnvParam`, `aSetEnvParam2`, `aEnvMixer2` | in `0x380`; out dry `0x900/0xAA0` (or haas temp `0x580`), wet `0xC40/0xDE0` |
| **Haas delay** (only if `use_haas_effect`) | 1235-1240 -> 1399-1466 | DMEMMove/ResampleZoh/Load/Save + `aAddMixer(.., DMEM_HAAS_TEMP, dmemDest, 0x7FFF)` | `0x580` -> L or R |

DMEM map (`driver.c:14-24`, `driver.h:15-17`):

```c
#define DMEM_TEMP 0x380            // mono voice signal (200 s16) / final interleave output
#define DMEM_WET_TEMP 0x3A0
#define DMEM_COMB_TEMP 0x720
#define DMEM_LEFT_CH 0x900         // dry L accum (0x1A0 bytes = 208 s16)
#define DMEM_RIGHT_CH 0xAA0        // dry R accum
#define DMEM_WET_LEFT_CH 0xC40     // reverb send L
#define DMEM_WET_RIGHT_CH 0xDE0    // reverb send R
#define DMEM_UNCOMPRESSED_NOTE 0x540
#define DMEM_COMPRESSED_ADPCM_DATA 0x900
#define DMEM_HAAS_TEMP 0x580
#define DMEM_SURROUND_TEMP 0x480
// DMEM_1CH_SIZE = 13*16*2 = 0x1A0, DMEM_2CH_SIZE = 0x340
```

### 1.5 rspsim execution (`src/static/jaudio_NES/internal/rspsim.c`)

* `static u8 DMEM[0x1000]` (`rspsim.c:8`). `RspStart2` -> `RspStart(pTaskCmds, allTasks)` (`rspsim.c:45-665`). The switch is on `cmdHi >> 24`, and unknown opcodes are **silently ignored** (no default case), so new PC-only opcodes are safe.
* ADPCM decode `A_CMD_ADPCM` (`rspsim.c:107-213`). RESAMPLE, 4-tap polyphase `RES_FILTER` (`rspsim.c:221-292`). MIXER/ADDMIXER with saturating `dst += (src*gain)>>15` (`rspsim.c:345-366`). PCM8 (`576-603`). FIR (`605-658`).
* **ENVMIXER** (`rspsim.c:455-574`): input `var_r17 = DMEM[((cmdHi>>16)&0xFF)*16]`. Outputs are 4 DMEM pointers, one per byte of `cmdLo` (dry L, dry R, wet L, wet R, each `addr>>4`). Count = `(cmdHi>>8)&0xFF` samples. Gains come from `SETENVPARAM2` (`envParam2_0` = vol L, `envParam2_1` = vol R, `rspsim.c:450-453`) and `SETENVPARAM` (reverb vol `envParam1_0` plus three ramps, `rspsim.c:441-448`). Core:

```c
s32 var_r4_7 = (temp_r0_6 * envParam2_0) >> 16;   // dry L sample
s32 var_r12_2 = (temp_r0_6 * envParam2_1) >> 16;  // dry R sample
if (temp1) { var_r4_7 = -var_r4_7; ... }          // strong_right/left phase flips (bits 1/0)
...
f32 var_f2 = ((var_r4_7 * envParam1_0) >> 16) + ...;  // wet = dry * reverbVol  (wet derived from panned dry!)
...
*var_r18++ = sat(var_r18[0] + var_r4_7);  // dry L dest
*var_r19++ = sat(var_r19[0] + var_r12_2); // dry R dest
*var_r20++ = sat(var_r20[0] + var_f2);    // wet L dest
*var_r21++ = sat(var_r21[0] + var_f5);    // wet R dest
if ((j & 3) == 3) { envParam2_0 += envParam1_2; envParam2_1 += envParam1_3; envParam1_0 += envParam1_1; } // ramp every 8 samples
```

  The dest packing constants are in `driver.c:36-39`:
  `Env_Data_L3 = 0x90AAC4DE` (dry 0x900/0xAA0, wet 0xC40/0xDE0), `Env_Data_L1 = 0x58AAC4DE` (dry L -> haas temp 0x580), `Env_Data_L2 = 0x9058C4DE` (dry R -> 0x580).
* **INTERLEAVE + final resample to 32 kHz** (`rspsim.c:368-392`):

```c
case A_CMD_INTERLEAVE: {
    u16 inL = cmdLo >> 16; u16 inR = cmdLo & 0xFFFF; u16 out = cmdHi & 0xFFFF;
    u16 count = ((cmdHi >> 16) & 0xFF) << 3;            // 200 input samples per channel
    ...
    Jac_Resample16(pInL, pInR, pOut, count, JAC_FRAMESAMPLES >> 2, finalr_state, &finalr_phase, flag); // -> 140 stereo
```

  `Jac_Resample16` (`rspsim.c:667-802`) is a stateful 4-tap stereo resampler that writes interleaved L,R.
* Output: `aSaveBuffer2(aiBuf, DMEM_TEMP, 560 bytes)` per update into `tmp_buf` (4 x 280 s16 = 1120 s16 = `DAC_SIZE`). `Neos_Update` copies it to `dsp_buf` (`neosthread.c:41`). `MixInterleaveTrack` adds it into `dac[]` (`aictrl.c:194-218`). Then `AIInitDMA` (`pc_audio.c:117-145`) applies `g_pc_settings.master_volume` and writes the ring.

### 1.6 Rates and sizes (authoritative)

| Constant | Value | Source |
|---|---|---|
| internal sampling freq (nominal) | 48000 (`0xbb80`) | `audioconst.c:8`, `memory.c:969` |
| `refresh_rate` | 60 | `system.c:1518` |
| `num_samples_per_frame_target` | 800 | `memory.c:970` |
| `updates_per_frame` | 4 (spec=1) | `memory.c:971,1021`, `audioconst.c:9` |
| `num_samples_per_update` | 200 (`800/4 & ~7`) | `memory.c:974-975` |
| `num_channels` (voices) | 24 | `audioconst.c:10`, `memory.c:1001`, `AGC.maxChan=0x18` `audioconst.c:33` |
| groups | 5 (`AUDIO_GROUP_MAX`), 16 subtracks each | `audiocommon.h:20-21`, `audioconst.c:11` |
| `JAC_FRAMESAMPLES` / `DAC_SIZE` | 560 / 1120 | `rate.c:6-7` |
| final out per update | 140 stereo @ 32 kHz | `rspsim.c:389` |
| effective internal rate | 45714 Hz (200 in -> 140 out @32k) | derived |
| Acmd buffer per task | `NEOSTHREAD_ACMD_BUF_NUM = 1600` (no bounds check) | `neosthread.c:18,26` |
| `AG.max_audio_cmds` (unused on PC) | 24*20*4+30+400 = 2350 | `memory.c:1029` |
| SDL device | 32000 Hz s16 stereo, 512 samples | `pc_audio.c:100-114` |

---

## 2. Voice / note structures, where the mono signal lives, where pan/vol is applied, hook points

### 2.1 Structs (`include/jaudio_NES/audiostruct.h`)

```c
/* sizeof(commonch) == 0x20 */                      // audiostruct.h:242-277  (copied per update by __Nas_PushDrvReg)
typedef struct commonch_ {
    vu8 enabled : 1; u8 needs_init : 1; u8 finished : 1; u8 unused : 1;
    u8 strong_right : 1; u8 strong_left : 1; u8 strong_reverb_right : 1; u8 strong_reverb_left : 1;
    u8 reverb_idx : 3; u8 __book_ofs : 2; u8 is_synth_wave : 1; u8 has_two_parts : 1; u8 use_haas_effect : 1;
    u8 gain; u8 haas_effect_left_delay_size; u8 haas_effect_right_delay_size;
    u8 target_reverb_volume; u8 harmonic_idx_cur_and_prev; u8 comb_filter_size;
    u16 target_volume_left;   /* 0x08 */
    u16 target_volume_right;  /* 0x0A */
    u16 frequency_fixed_point; u16 comb_filter_gain;
    union { wtstr* tuned_sample; s16* wave_sample_addr; };
    s16* filter;
    /* 0x18 */ u8 _18;                     // UNUSED by NEOS -> candidate: HRTF source id
    /* 0x19 */ u8 surround_effect_idx;
    /* 0x1A */ u8 book_ofs;
    /* 0x1B */ u8 _1B[4];                  // UNUSED -> candidate: mono target volume
} commonch;

/* sizeof(driverch) == 0x20 */                      // audiostruct.h:292-309 (persistent per-voice DSP state)
typedef struct driverch_ {
    u8 at_loop_point : 1; u8 stop_loop : 1; u8 sample_dma_idx;
    u8 prev_haas_effect_left_delay_size; u8 prev_haas_effect_right_delay_size;
    u8 cur_reverb_vol; u8 num_parts; u8 comb_filter_needs_init; u8 vel_conv_table_idx;
    u16 sample_pos_fractional_part; u16 surround_effect_gain; s32 sample_pos_integer_part;
    synthparams* synth_params;
    s16 current_volume_left;   /* 0x14 */  // ramped ENVMIXER state
    s16 current_volume_right;  /* 0x16 */
    u8 _18[8]; // unused?                   // candidate: current mono volume
} driverch;

/* sizeof(channel) == 0x100 */                      // audiostruct.h:353-359
struct channel_ { link link; driverch driver_ch; playbackch playback_ch; commonch common_ch; u8 _F0[0x10]; };
// playbackch (audiostruct.h:329-350): previous_parent_note 0x10, current_parent_note 0x14, wanted_parent_note 0x18,
//   params (playbackparams: target_reverb_volume, gain, pan, surround_effect_idx, stereo_phase, ..., pitch, velocity), adsr_envp, ...
// note (audiostruct.h:588-651): ..., u8 pan 0x06, u8 note_pan 0x07, ..., channel* channel 0x3C, ..., sub* sub_track 0x60
// sub  (audiostruct.h:484-538): ..., u8 new_pan 0x0A, u8 pan_channel_weight 0x0B, ..., u8 subtrack_idx 0x11, ...,
//   f32 volume_scale 0x2C, f32 volume 0x30, s32 pan 0x34, ..., group* group 0x50, ..., s8 port[8] 0xC8
// group (audiostruct.h:541-585): ..., s8 group_idx 0x07, ..., sub* subtracks[16] 0x38, ...
// AudioGlobals AG (audiostruct.h:818-965): channels 0x3784, groups[5] 0x3788, notes[128] 0x3E68, main_group 0x87D0,
//   common_channel 0x14 (updates_per_frame*num_channels commonch snapshots), sound_mode 0x28BE, audio_port_cmds[2048] (PC)
```

The per-voice state is indexed by `chan_id` = index into `AG.channels[0..23]`. `Nas_SynthMain` receives `chan_id` plus that update's `commonch` snapshot (`&AG.common_channel[update*N + chan]`) and the voice's `driverch`.

### 2.2 How pan/volume become L/R gains (`channel.c:18-124`)

```c
panScale = pan & 0x7F;
if (phaseEffects && AG.sound_mode == SOUND_OUTPUT_HEADSET) {       // 45-56: haas + PhoneLeft law
    chan->common_ch.haas_effect_right_delay_size = CDELAYTABLE[halfPanIdx];
    chan->common_ch.haas_effect_left_delay_size = CDELAYTABLE[0x3F - halfPanIdx];
    chan->common_ch.use_haas_effect = TRUE;
    volL = PhoneLeft[panScale]; volR = PhoneLeft[0x7F - panScale];
} else if (phaseEffects && AG.sound_mode == SOUND_OUTPUT_STEREO) { // 57-89: WideLeft law + strong (phase-invert) flags
    ...
} else switch (AG.sound_mode) {
    case SOUND_OUTPUT_MONO: volL = 0.707f; volR = 0.707f; break;    // 92-97
    default: volL = StereoLeft[panScale]; volR = StereoLeft[0x7F - panScale]; // 98-103 (cos law: constant power)
}
chan->common_ch.target_volume_left  = (s32)((velocity * volL) * (0x1000 - 0.001f));   // 115
chan->common_ch.target_volume_right = (s32)((velocity * volR) * (0x1000 - 0.001f));   // 116
```

`phaseEffects = playback_ch.stereo_headset_effects = subtrack->stereo_effects` (`channel.c:31,857`). Tables are in `audiotable.c`: `CDELAYTABLE` 297, `PhoneLeft` 302, `WideLeft` 320, `StereoLeft` 339 (`StereoLeft[64] = 0.7027`, so L^2+R^2 is about 1). `velocity` already contains note velocity x subtrack volume^2 x group fade x ADSR (`channel.c:299-343`, `effect.c:20-27,60-66`). Distance attenuation from the game is folded in through `SET_VOL_SCALE`.

In `Nas_Synth_Envelope` (`driver.c:1299-1397`) the target is `<<4` (Q16-ish, 65520 = 1.0). It ramps from `driver->current_volume_*` in `samples_per_update>>3` steps (`driver.c:1331-1353`) and emits:

```c
aSetEnvParam(cmd++, curReverbVol, rampReverb, rampLeft, rampRight);           // 1378
cmd->words.w0 = _SHIFTL(A_CMD_SETENVPARAM2, 24, 8); cmd->words.w1 = (curVolLeft<<16)|curVolRight; // 1380-1387
aEnvMixer2(cmd++, dmem, samples_per_update, (curReverbVolAndFlags & 0x80) >> 7,
          common->strong_reverb_right, common->strong_reverb_left,
          common->strong_right, common->strong_left, dmemDests, Env_DataH);     // 1392-1394
```

Haas: `Nas_Synth_Delay` (`driver.c:1399-1466`) delays one channel and mixes it into L or R with `aAddMixer(cmd++, ALIGN_NEXT(size, 64), DMEM_HAAS_TEMP, dmemDest, 0x7FFF)` (`driver.c:1463`).

### 2.3 Where the mono pre-pan signal exists

* **DMEM `0x380` (`DMEM_TEMP`), `samples_per_update` (= 200) s16.** It is valid from `Nas_Synth_Resample` (`driver.c:1157`) through FIR/comb (`1184-1209`) until `Nas_Synth_Envelope` (`1232`) consumes it. It is post-pitch, post-filter and post-comb, and before velocity/pan/volume (`Nas_DistFilter` gain is a no-op on PC).
* It exists only inside rspsim during command execution, which happens one audio call after the list was built. So capture must be an **Acmd executed by rspsim**, not C code in `driver.c`.

### 2.4 Pan/volume/surround/haas summary

* Volume and pan: only `A_ENVMIXER` (`rspsim.c:455-574`), with params from `aSetEnvParam`/`aSetEnvParam2` built in `Nas_Synth_Envelope` (`driver.c:1299-1397`).
* Haas: only when `common->use_haas_effect`, which needs HEADSET mode + subtrack stereo_effects (`channel.c:45-53`). Applied in `driver.c:1235-1240`, 1399-1466.
* Surround: `AG.sound_mode == SOUND_OUTPUT_DOLBY_SURROUND (4)` only (`driver.c:1221-1227`, 1321-1329). `Na_SetOutMode` (`game64.c_inc:3263-3276`) only ever selects 0 (STEREO), 1 (HEADSET) or 3 (MONO), so **surround never runs on PC**.
* Reverb send: same ENVMIXER (wet = panned dry x reverb vol). Delay lines are processed per update (`driver.c:580-638`).

### 2.5 Cleanest hook points

**(a) Capture each voice's mono signal.** In `Nas_SynthMain`, between the end of the comb filter (`driver.c:1209`) and `Nas_Synth_Envelope` (`driver.c:1232`), emit a PC-only Acmd:

```c
#ifdef TARGET_PC
if (tap != NULL) { aPcHrtfTap(cmd++, DMEM_TEMP, tap); }   /* w0 = 0x40<<24 | 0x380, w1 = (u32)tap */
#endif
```

In `rspsim.c`, add `case A_CMD_PC_HRTF_TAP: Jac_bcopy(DMEM_OFS(cmdHi & 0xFFFF), ((PcHrtfTap*)cmdLo)->pcm, tap->count*2);`. Take the gain ramp from the same values `Nas_Synth_Envelope` computes. Two options:
* Exact: store `velocity*4095.999` in `commonch._1B[0..1]` in `Nas_smzSetParam` (`channel.c:115`), keep the current mono volume in `driverch._18[0..1]`, and ramp exactly like L/R (25 steps of 8 samples).
* Cheap: `g = hypot(target_volume_left, target_volume_right)`. This is exact for `StereoLeft`, about -2..+1 dB off for `WideLeft`/`PhoneLeft` at extreme pans.

**(b) Skip the voice from the normal dry mix, keep its reverb send.** Pass an "HRTF" flag into `Nas_Synth_Envelope` (`driver.c:1299`). When it is set:
* Force the non-haas branch.
* Use `dmemDests = 0x546EC4DE`: dry L -> sink `0x540`, dry R -> sink `0x6E0`, wet unchanged at `0xC40/0xDE0`.
* Skip `Nas_Synth_Delay` (`driver.c:1235-1240`).

The ENVMIXER still runs with the original L/R gains, so the reverb send stays exactly as original. The sinks `0x540..0x870` are scratch at that moment: `UNCOMPRESSED_NOTE`, `HAAS_TEMP`, `COMB_TEMP` and the `0x800` veloconv table are all rewritten before each voice uses them, and `WET_TEMP 0x3A0-0x6E0` is only live before the voice loop (`driver.c:590-610`). Dest addresses must be multiples of 16 and below 0xFF0 (8-bit `>>4` encoding). Setting both dry gains to 0 would NOT work, because wet = dry x reverb in rspsim.

**(c) Mix HRTF back.** In `Nas_DriveRsp`, right before `aInterleave2` (`driver.c:648`), emit `aPcHrtfMix(cmd++, &pc_hrtf_upd[slot][updateIndex])`. rspsim then calls the Steam Audio stage for the voices tapped in this update and saturating-adds the binaural L/R into `DMEM_LEFT_CH 0x900` / `DMEM_RIGHT_CH 0xAA0` (200 s16 each). The existing INTERLEAVE/`Jac_Resample16` then takes everything to 32 kHz together, so there is no extra resampler and timing is sample-aligned with the rest of the mix.

---

## 3. Positional sound effects: how pan/vol/distance are computed and what reaches the engine

### 3.1 Mic-relative math (`src/audio.c:16-35`)

```c
static void sAdo_Calc_MicPosition_common(f32* fcalc, u16* scalc, const xyz_t* pos) {
    camera_pos = Camera2_getMicPos_p((GAME_PLAY*)gamePT);   // &play->camera.mic_pos (m_camera2.c:827-829)
    posd.x = pos->x - camera_pos->x;
    posd.z = pos->y - camera_pos->y;   // vertical stored in "z"
    posd.y = pos->z - camera_pos->z;   // depth stored in "y"
    val = atans_table(posd.y, posd.x); // atans_table(dz, dx): 0=+Z(south), 0x4000=+X(east), 0x8000=-Z(north)
    *fcalc = sqrtf(dx^2 + dy^2 + dz^2); // 3D distance
    *scalc = val;
}
```

* `atans_table(x, y)` (`src/system/sys_math_atan.c:101-146`) returns `atan2(y, x)` in s16 units, measured from the first argument's axis.
* The angle is **world-space, not camera-relative**. The camera yaw is normally fixed (looking north, `direction.y = 0x8000`), so in practice it equals the screen-relative angle with 0x8000 = ahead/top of screen. The vertical offset only enters the distance.
* The train uses identical math: `m_train_control.c:57-74` (`angle = atans_table(z, x)`).

### 3.2 Listener (mic) position and orientation

* `Camera2.mic_pos` (`include/m_camera2.h:322`) is set by `Camera2_SetMicPos` (`src/game/m_camera2.c:847-922`) after each camera process (call sites `m_camera2.c:1023,1303,...,2651`).
  * Fixed-mic scenes (`Camera2_Check_MicPosFix`, `m_camera2.c:831-845`): `mic = player + (sin(0)*77, 240, cos(0)*77)`, i.e. 77 units south (toward the camera) and **240 units above the player** (`m_camera2.c:865-871`).
  * Other scenes: derived from `lookat.eye` and `camera.direction` (`m_camera2.c:873-919`).
* Orientation: the original audio doesn't use it. It is available as `play->camera.direction.y` (s16 yaw, `m_camera2.c:53`: `atans_table(eye-center .z, .x) + 0x8000`, getter `getCamera2AngleY` `m_camera2.c:572-574`) and `play->camera.lookat.{eye,center,up}` (`m_camera2.h:284-288`).
* Consequence for HRTF: player-centered sounds sit about 252 units ahead and below the mic, at roughly -72 degrees elevation. Use azimuth-only, or scale elevation down (configurable).

### 3.3 Angle/distance -> pan/volume (`game64.c_inc`)

```c
u8 angle2pan(u16 angle, f32 dist) {             // game64.c_inc:733-749
    angle >>= 8;
    if (angle >= 0x40 && angle <= 0xc0) { a = 0x80 - (angle - 0x40); if (a == 0x80) a = 0x7f; } // right..front..left -> 127..64..0
    else if (angle >= 0xc1) { a = angle - 0xc0; }  // left..behind -> 1..63
    else { a = angle + 0x40; }                     // behind..right -> 64..127
    a = pan_kochou(a, v);                          // width by sou_out_mode: x1.6 stereo, x0.75 headphones, unchanged mono (710-731)
    return a;
}
f32 distance2vol(f32 distance) {               // 751-765: 0 beyond SOU_ONGEN_AREA1=540, else 1.15 - 1.15/540^2 * d^2
```

Front (0x8000) and back (0x0000) both give pan 0x40. **Front/back is lost at this point.**

### 3.4 Entry points, what they store, which subtrack they drive

Group usage (`game64.c_inc:18-22`): `SE_GROUP=0`, `BGM0_GROUP=1`, `FTR_INST_GROUP=2`, `BGM1_GROUP=3`, `VOICE_GROUP=4`. SE sequence 242 starts in `Sou_InitAudio` (`game64.c_inc:1782`).

| sAdo wrapper (`src/audio.c`) | Na_* (`game64.c_inc`) | Positional data kept | Engine target |
|---|---|---|---|
| `sAdo_OngenTrgStart` 135-141 | `Na_OngenTrgStart` 3214-3261 -> `Sou_PosTrgStart` 3122-3193 (`angle2pan` 3148, `distance2vol` 3145) -> `Sou_TrgStart` 800-935 | `sou_trg_se[slot].pan/volume` (struct 74-87, array 360) | SE subtrack 0..5 (slot) or 14 (mono flag) |
| `sAdo_OngenTrgStartSpeed` 278-285 | `Na_OngenTrgStartSpeed` 3195-3212 | same | same |
| `sAdo_FloorTrgStart` 157-163 | `Na_FloorTrgStart` 3282-3290 | same | same |
| `sAdo_PlyWalkSe`/`Room` 61-75, `sAdo_NpcWalkSe`/`Room` 77-91 | `Na_PlyWalkSe` 2011, `Na_PlyWalkSeRoom` 2031, `Na_NpcWalkSe` 2067, `Na_NpcWalkSeRoom` 2077 -> `Sou_WalkSe` 1973-2009 (`angle2pan` 1986) -> `Sou_TrgStart` | same | SE 0..5 |
| `sAdo_SysTrgStart` 57-59 (UI/system) | `Na_SysTrgStart` 1929-1971 (pan 0x3f, distance 0) -> `Sou_TrgStart` | non-positional | **same SE 0..5 slots**, so the positional flag must be tracked per start |
| `sAdo_OngenPos` 125-133 (gated by `S_ongenpos_refuse_fg`) | `Na_OngenPos(id, index, angle, dist)` 3001-3119: `sou_ongen_entry[50]` (`_00`=ongen id, `_06`=SE index, `pan`, `distance`; struct 64-72) -> `sou_lev_ongen_data[4]` (`_04`=ongen id, `_08`=SE, `distance`; struct 24-34) and `sou_lev_se[j].pan` | ongen id (u32, usually an actor pointer), pan, distance | SE subtrack **8+j** (j=0..3), driven by `Sou_LevSet` 1243 / `Sou_LevMake` 1154-1180 / `Sou_Ongen_Lev_Cont` 1265-1367 / `Sou_Ongen_Lev_Prog` 1369-1442 |
| `sAdo_RoomIncectPos` 394-400 | `Na_RoomIncectPos` 3823-3932 (re-triggers `Na_OngenTrgStart`) | via trg slots | SE 0..5 |
| `sAdo_RhythmPos` 209-215 | `Na_RhythmPos` 3388-3402 (sets VOL_SCALE+PAN directly) | none | FTR_INST subtrack = `Na_GetRhythmSubTrack(id)` (`rhythm.c:73-80`, 14 buffers `rhythm.c:24`) |
| `sAdo_FurnitureInst` 177-183 / `sAdo_FurnitureInstPos` 402-408 | `Na_FurnitureInst` (`melody.c:711-738`) / `Na_FurnitureInstPos` 3934-3951 | `na_melody_id_hist[2]` (`melody.c:12`) | FTR_INST subtrack 14/15 |
| `sAdo_MDPlayerPos` 221-227 | `Na_MDPlayerPos` 3432-3475 -> `Sou_GroupControl_MD(1/3, pan, vol)` 693-708 (+ `Na_OngenPos(id, 0x4e, ..)`) | none | **all 16 subtracks of BGM groups 1 and 3** |
| `sAdos_KishaStatusLevel` 257-260 (train) | `Na_KishaStatusLevel` 3562-3589 -> `Na_OngenPos(.., 0x10, ..)`, `Na_OngenTrgStart` | angles/distances only (no world pos) | SE lev / trg |
| `sAdo_VoiceSe` 97-99 | `Na_VoiceSe` 2557-2985 -> `Sou_VoiceStart` 796 / `Sou_VoiceMake` 1145-1152 (pan from `sou_voice_se[i].pan` = 0x3f) | none | VOICE_GROUP subtrack 0/1 |

Every frame `Sou_TrgMake` (1132-1143) resends `SET_VOL_SCALE`, `SET_FREQ_SCALE`, `SET_PAN` and `REVERB_VOLUME` for SE subtracks 0..5, and `Sou_LevMake` (1154-1180) does the same for 8..13. Trigger-SE pan is **fixed at trigger time** and not updated as the listener moves.

### 3.5 Is the 3D position kept? No.

* Below `sAdo_*`, only `(u16 angle, f32 distance)` survive. Below `Na_*`, only `(u8 pan, f32 vol, u8 reverb)` per (group, subtrack) are sent to the engine through `AUDIOCMD_OP_SUB_SET_PAN` / `SET_VOL_SCALE` / `SET_REVERB_VOLUME` (`audiocommon.h:338-358`, handled in `__SetSubParam` `sub_sys.c:515-615`).
* The engine never sees ongen ids or positions. The ongen id lives only in game-side tables (`sou_ongen_entry[i]._00`, `sou_lev_ongen_data[j]._04`).

### 3.6 Associating a voice with its source each frame

```
channel c = AG.channels[chan_id]
note* n = c.playback_ch.current_parent_note;          // NA_NO_NOTE ((note*)-1) when releasing
if (n == NA_NO_NOTE) n = c.playback_ch.previous_parent_note;   // set at channel.c:624
sub* s = n->sub_track;  group* g = s->group;
gidx = g - AG.groups (0..4; main_group/null_sub_track are not in AG.groups)
sidx = s->subtrack_idx                                 // set at track.c:2191
```

Robust variant: in `Nas_EntryTrack` (`channel.c:813-859`), after `Nas_StartVoice` (which zeroes `common_ch`), store `common->_18 = 1 + gidx*16 + sidx`. It persists through the release tail and is copied into every per-update snapshot by `CopyStc` (`driver.c:161`, `astest.c:3-5`), so `Nas_SynthMain` sees it directly as `common->_18`. 0 means no source.

Slot -> game source:
* SE 0..5: `sou_trg_se[s]`.
* SE 8..11: `sou_lev_se[s-8]` <-> `sou_lev_ongen_data[s-8]._04` (ongen id) <-> `sou_ongen_entry[k]._00`.
* SE 12/13: system lev (`sou_sys_lev`).
* SE 14: mono trg.
* SE 6: melody voice (`melody.c:636,744`).
* SE 7: chime.
* FTR 0..13: rhythm buffer (`current_buffer_id`).
* FTR 14/15: `na_melody_id_hist`.
* BGM 1/3: MD player when an MD BGM plays (`Sou_Na_BgmStart` 1537-1542).
* VOICE 0/1: animalese.

---

## 4. Positional vs non-positional sounds

| Sound | Path | Positional? | HRTF candidate |
|---|---|---|---|
| BGM (town hourly music, indoor music) | groups 1/3, `Sou_BgmStart` 1444, `Sou_GroupControl(.., 63, ..)` 676-691 | No | No |
| K.K./stereo/record furniture music | `Na_MDPlayerPos` -> whole BGM group pan/vol | Yes, one point per group | Optional (all BGM voices as one source; default off) |
| UI / menu / system SE | `Na_SysTrgStart` 1929 (pan 0x3f) | No | No |
| Footsteps (player and NPCs) | `Sou_WalkSe` 1973 (trg SE) | Yes, position at the step | Yes |
| Tool, tree, weed, flag, ball, net, ... | `sAdo_OngenTrgStart` (e.g. `m_player_sound.c_inc:41,212,216,242`, `ac_flag.c:183-319`, `ac_effectbg.c:792-1149`) | Yes (trigger) | Yes |
| NPC voices "animalese" | `Na_VoiceSe` -> VOICE_GROUP 0/1, pan 0x3f (`sou_voice_se_init` 311-322) | **No** (speaker position is never passed) | Later: would need the talk system to pass the speaker actor pos |
| River | `ac_field_draw.c:268-271` -> `aFD_OperateWaterSound(.., ongen_type 1, se 11)` -> 2 nearest BG sound-source points per block (`ac_field_draw.c:88-186`, `sAdo_OngenPos` 177) | **Yes**: point sources (nearest 2) re-evaluated each frame | Yes (consider spatialBlend < 1, area sound) |
| Ocean waves | same, `ongen_type 2, se 28` (0x1C), `ofs_z 175`, row search (`ac_field_draw.c:268`) | Yes | Yes (blend < 1) |
| Waterfall | `ac_fallS_move.c_inc:8`, `ac_fallSESW_move.c_inc:8`: `sAdo_OngenPos(actor, 12, &pos)`; river/waterfall arbitration in `Na_OngenPos` 3024-3034 | Yes | Yes |
| Pond, frogs | `ac_field_draw.c:284,292` (`sAdo_OngenPos` se 0xA1 / 0x16) | Yes | Yes |
| Outdoor insects (cicada, cricket, grasshopper, mole cricket...) | `ac_ins_semi.c:251,280`, `ac_ins_batta.c:140-426`, `ac_ins_kera.c:252-342` (OngenPos levels); escape sounds via OngenTrgStart | Yes | Yes |
| Caged/room insects (furniture) | `ac_sum_suzumushi.c:23` etc. -> `sAdo_RoomIncectPos` -> periodic `Na_OngenTrgStart` | Yes | Yes |
| Gyroids (haniwa) | `Na_RhythmPos` (FTR 0..13) | Yes | Yes |
| Furniture instruments | FTR 14/15 | Yes | Yes |
| Furniture TVs/clocks/fans etc. | `src/furniture/*` -> `sAdo_OngenPos` / `sAdo_FurnitureInstPos` | Yes | Yes |
| Train | `m_train_control.c:73` -> `sAdos_KishaStatusLevel` (angles only) | Yes (angle only, no world pos) | Yes (azimuth from angle) |
| Rain / wind / ambience levels | `Na_SysLevStart` 3292-3337 -> SE lev slots 12/13 | No | No |
| Chime / town-tune melody voice | SE 7 / SE 6 | No | No |

At most 4 positional "level" sources play at once (`sou_lev_ongen_data[4]`, SE 8..11). Trigger SEs use 6 shared slots (SE 0..5) plus mono slot 14. Ambient river/ocean/waterfall **are** positional point sources: the river and ocean sources are the nearest map sound-source points, so they move as the player walks.

---

## 5. Threading, and passing per-source data safely

What runs where:
* **Game thread:** actor updates -> `sAdo_*` -> `Na_*`. All `sou_*` tables, `angle2pan` and `distance2vol` are game-thread-only state. `Na_GameFrame` -> `Nap_PortSet` writes the command ring without a lock (`sub_sys.c:221-234`), then `Nap_SendStart` publishes it through the mutex-protected `Z_osSendMesg` (`os.c:46-72`). Benign racy reads of engine state from the game thread: `Nap_ReadSubPort`/`Nap_ReadGrpPort` (`sub_sys.c:426-441`), `AG.groups[..].flags.enabled` (`game64.c_inc:642`), `Neos_CheckBoot` (`neosthread.c:70-72`).
* **Audio producer thread:** everything from `pc_audio_process_frame` down. That includes port command application (`CreateAudioTask`, `sub_sys.c:728-739`), sequencer, channel updates, Acmd build, rspsim, `AIInitDMA`. It also runs `NA_VFRAME_CALLBACK` (`sub_sys.c:691-693`) and the rhythm seq callbacks registered from the game (`rhythm.c:37-38`), so some game64 code already executes on the audio thread.
* **SDL device thread:** ring read only.

The mutex in `Z_osSendMesg`/`Z_osRecvMesg` (`os.c:6-117`) is the release/acquire point. Commands written before `Nap_SendStart` are visible once the audio thread receives the message. `Nap_PortSet` silently drops commands when 2048 are outstanding (`sub_sys.c:225-227`).

Recommended transport for directions (ordered with pan and port starts):
1. **New sub opcode** `AUDIOCMD_OP_SUB_PC_SET_HRTF = 0x30`. Free range 0x16..0x3F (`audiocommon.h:338-358`). It is dispatched by `Nap_Process1Command` (`sub_sys.c:299-327`) when `opcode & 0xC0 == 0` and `arg1 < 16`.
   * Payload: `param.asU32 = az_u16 << 16 | (u8)el_s8 << 8 | blend_u8`; `arg2` = flags (bit0 positional).
   * Handle it in `Nap_Process1Command`, where `arg0` (group) and `arg1` (subtrack) are directly available. Store into an audio-thread-owned `pc_hrtf_sub[5][16]`.
   * Send it right after each `SET_PAN` in `Sou_TrgMake` (1141), `Sou_LevMake` (1169), `Na_RhythmPos` (3400), `Na_FurnitureInstPos` (3946), `Na_FurnitureInst` (`melody.c:737`), `Sou_GroupControl_MD` (705-707), and in the mono branch of `Sou_TrgStart` (861).
   * Cost: about 12-30 extra commands per frame, well under the 2048 capacity.
2. Alternative: a triple-buffered snapshot (SDL_atomic index) published **before** `Nap_SendStart` (`game64.c_inc:1855`) and read **after** the port drain (`sub_sys.c:739`). It can carry full float vectors, but it can be up to one game frame out of order relative to commands.
3. Global on/off: `SDL_atomic_t`, latched once per audio frame in `Neos_Update` (`neosthread.c:30`). That keeps one task's command list and its execution consistent.

Steam Audio objects: create on the game thread at startup or first enable (`iplHRTFCreate` is expensive, see phonon.h docs). Use them only on the audio thread. Release them only after `pc_audio_shutdown` joins the producer (`pc_audio.c:202-213`).

---

## 6. Implementation plan

### 6.1 Data structures

```c
/* pc/include/pc_hrtf.h */
#define PC_HRTF_MAX_CH      24      /* AG.num_channels / AGC.maxChan */
#define PC_HRTF_MAX_UPD      8      /* updates_per_frame = 4; headroom */
#define PC_HRTF_MAX_FRAME  256      /* num_samples_per_update = 200 */

typedef struct {            /* audio-thread state per (group, subtrack), written by port cmd 0x30 */
    u8  flags;              /* bit0 positional */
    u8  blend;              /* spatialBlend * 255 */
    u16 az;                 /* listener-relative azimuth, AC s16 convention (0x8000 = ahead) */
    s8  el;                 /* degrees */
} PcHrtfSub;
extern PcHrtfSub pc_hrtf_sub[5][16];

typedef struct {            /* one per (task slot, update, voice) -> referenced by Acmd w1 */
    u8   chan, init;        /* init = common->needs_init at build -> iplBinauralEffectReset */
    u16  count;             /* 200 */
    s32  vol_q16, vol_step; /* mono gain ramp, step every 8 samples (mirror ENVMIXER) */
    float dir[3], blend;    /* Steam listener space: +x right, +y up, -z ahead */
    s16  pcm[PC_HRTF_MAX_FRAME];
} PcHrtfTap;
typedef struct { int n; PcHrtfTap* tap[PC_HRTF_MAX_CH]; } PcHrtfUpdate;

static PcHrtfTap    s_taps[2][PC_HRTF_MAX_UPD][PC_HRTF_MAX_CH];  /* 2 = pc_task_buf double buffer */
static PcHrtfUpdate s_upd [2][PC_HRTF_MAX_UPD];
static IPLBinauralEffect s_fx[PC_HRTF_MAX_CH];                  /* one per voice */
```

Game side, all `#ifdef TARGET_PC` in `game64.c_inc` / `src/audio.c`:
* `PcHrtfSrc { u8 valid, has_pos; u16 angle; xyz_t pos; }` for `pc_trg_src[6]`, `pc_trg14_src`, `pc_ongen_src[50]` (parallel to `sou_ongen_entry`) and `pc_ftr_src[16]`.
* `pc_listener { xyz_t mic; s16 yaw; }` captured in `sAdo_Calc_MicPosition_common`.

### 6.2 Hook points

Game thread:
1. `src/audio.c:16-35` `sAdo_Calc_MicPosition_common`: also record `pc_listener.mic = *camera_pos`, `pc_listener.yaw = ((GAME_PLAY*)gamePT)->camera.direction.y`, and `pc_pending = {pos, valid=1}`. In each positional wrapper (lines 61-91, 125-141, 157-163, 177-183, 209-227, 278-285, 394-408), clear `pc_pending` after `Na_*` returns.
2. `game64.c_inc:733` `angle2pan`: capture `pc_cur = {angle, pending pos if valid}`. Every positional path calls this right before it stores the pan.
3. `Sou_TrgStart` (800-935): copy `pc_cur` into `pc_trg_src[subtrack]` at 886-892 / 925-931, and into the subtrack-14 source in the mono branch 859-865 (and send the HRTF cmd there). `Na_SysTrgStart` (1929) must clear `pc_cur` first, so UI sounds stay non-positional.
4. `Sou_TrgEndCheck` (974-997): when a slot is freed (`id = 0`), invalidate `pc_trg_src[i]`.
5. `Na_OngenPos` (3001-3119): store `pc_cur` into `pc_ongen_src[i]` at entry create (3051-3056) and update (3113-3116).
6. `Sou_TrgMake` (1132-1143) and `Sou_LevMake` (1154-1180): after `SET_PAN`, compute the direction from the stored world pos against the **current** `pc_listener`, so moving listeners and moving sources update every frame. For lev slots 0..3, resolve `sou_lev_ongen_data[index]._04` -> `sou_ongen_entry[k]` -> `pc_ongen_src[k]`. Slots 4..5 are non-positional. Then send `NA_COMMAND_AUDIO_SUBTRACK_PC_HRTF(group, sub, packed, flags)`.
7. `Na_RhythmPos` 3400, `Na_FurnitureInstPos` 3946, `melody.c:737`, `Sou_GroupControl_MD` 705-707 (optional; BGM off by default): send the HRTF cmd next to `SET_PAN`. `Sou_GroupControl` 689 and `Sou_VoiceMake` 1150: send non-positional.
8. Direction math (game thread), using AC world axes, which are already right-handed with +X right, +Y up and +Z toward the default camera, the same as Steam's convention:

```c
ahead = (sin_s(yaw), 0, cos_s(yaw));  right = (-ahead.z, 0, ahead.x);   // yaw 0x8000 -> ahead (0,0,-1)
rel   = has_pos ? pos - mic : (sin_s(angle), 0, cos_s(angle));         // angle-only fallback (train)
rel.y *= hrtf_elevation_scale;                                          // default ~0.3 (mic is 240 above player)
dir_l = normalize( dot(rel,right), rel.y, -dot(rel,ahead) );            // Steam listener space
// pack: az = atan2(dir_l.x, -dir_l.z) as u16, el = asin(dir_l.y) in degrees (s8)
// equivalently: iplCalculateRelativeDirection(ctx, pos, mic, ahead, up(0,1,0))   phonon.h:287
```

Audio thread:

9. `audiocommon.h:358` add the opcode and macro. In `sub_sys.c:299-327` `Nap_Process1Command`, add `if (opcode == 0x30) { pc_hrtf_sub[arg0][arg1] = unpack(param, arg2); return; }` before `__SetSubParam`.
10. `channel.c:858` (end of `Nas_EntryTrack`): `common->_18 = (g in AG.groups) ? 1 + gidx*16 + subtrack->subtrack_idx : 0;`
11. Optional exact gain: `channel.c:115-116`, also store `(u16)(velocity*4095.999f)` into `common_ch._1B[0..1]`.
12. `neosthread.c:34-35` (`Neos_Update`): `pc_hrtf_begin_build(cur)` latches `enabled`, picks tap slot `cur`, and resets `s_upd[cur][*].n`. The tap pools are keyed to the same `cur` as `pc_task_buf[cur]`, because execution happens one call later at `neosthread.c:39`.
13. `driver.c:717` (after `chan = &AG.channels[chan_id]`): `tap = pc_hrtf_tap_alloc(chan_id, common, driver, update_idx)`. It returns NULL unless enabled, `common->_18 != 0`, `pc_hrtf_sub[..].flags & 1`, and `AG.audio_params.num_samples_per_update == frameSize`. It fills `dir` and `blend` from `pc_hrtf_sub`, plus the gain ramp (mirroring `driver.c:1331-1353`: `vol_q16 = driver mono state`, `vol_step = ((target<<4) - cur) / (n>>3)`) and `init = common->needs_init`.
14. `driver.c:1209-1240`: `if (tap) { aPcHrtfTap(cmd++, DMEM_TEMP, tap); cmd = Nas_Synth_Envelope_PC(cmd, common, driver, n, DMEM_TEMP, HAAS_EFFECT_DELAY_NONE, flags, /*sink*/1); /* skip Nas_Synth_Delay */ } else { original }`. The sink variant uses `dmemDests = 0x546EC4DE` and forces the non-haas `SetEnvParam/SetEnvParam2` path (`driver.c:1376-1390`).
15. `driver.c:647-648`: `if (pc_hrtf_upd_count(updateIndex)) aPcHrtfMix(cmd++, &s_upd[slot][updateIndex]);` before `aInterleave2`.
16. `rspsim.c` switch (`64-665`), under `#ifdef TARGET_PC`:

```c
case 0x40: { PcHrtfTap* t = (PcHrtfTap*)cmdLo; Jac_bcopy(DMEM_OFS(cmdHi & 0xFFFF), t->pcm, t->count * 2); break; }
case 0x41: pc_hrtf_mix_update((PcHrtfUpdate*)cmdLo, DMEM_OFS(0x900), DMEM_OFS(0xAA0)); break;
```

17. `pc_hrtf_mix_update` (new `pc/src/pc_hrtf.c`):

```c
float acc[2][200] = {0};
for each tap t: if (t->init) iplBinauralEffectReset(s_fx[t->chan]);
   for i<200: in[i] = t->pcm[i] * (1/32768.f) * ((t->vol_q16 + t->vol_step*(i>>3)) / 65536.f) * g_hrtf_gain;
   IPLBinauralEffectParams p = { {dir}, interp, t->blend, s_hrtf, NULL };
   iplBinauralEffectApply(s_fx[t->chan], &p, &inBuf(1ch,200), &outBuf(2ch,200));
   acc += out;
for i<200: L[i] = sat16(L[i] + acc[0][i]*32768); R[i] = sat16(R[i] + acc[1][i]*32768);
```

Voices that stopped can be left alone: the ADSR release already ramps them to silence, and the next `needs_init` resets the effect. Optionally call `iplBinauralEffectGetTail` once.

18. Init/shutdown (`pc/src/pc_main.c:383` after `pc_settings_load`; `pc_audio.c:202-213` after the thread join):
    * `LoadLibraryA("phonon.dll")` and resolve the **decorated** stdcall names. The 32-bit DLL exports `_iplContextCreate@8`, `_iplContextRelease@4`, `_iplHRTFCreate@16`, `_iplHRTFRelease@4`, `_iplBinauralEffectCreate@16`, `_iplBinauralEffectApply@16`, `_iplBinauralEffectReset@4`, `_iplBinauralEffectRelease@4`, `_iplBinauralEffectGetTail@8`, `_iplCalculateRelativeDirection@52`, `_iplAudioBufferAllocate@16`, `_iplAudioBufferFree@8` (verified with objdump). `IPLCALL` is `__stdcall` (`phonon.h:24-25`).
    * `IPLContextSettings{version=STEAMAUDIO_VERSION (4.8.1), simdLevel=IPL_SIMDLEVEL_SSE2..AVX2}`.
    * `IPLAudioSettings{samplingRate = 48000 (or 45714, the effective rate; Steam resamples HRIRs to any rate), frameSize = 200}` (`phonon.h:1266-1273`).
    * `IPLHRTFSettings{IPL_HRTFTYPE_DEFAULT or SOFA, volume, normType = RMS}` (`phonon.h:1405-1425`).
    * 24 `iplBinauralEffectCreate`.
    * On any failure, log, keep HRTF off, and continue normally.
19. Settings (`pc/include/pc_settings.h:21`, `pc/src/pc_settings.c:20,65-67,117-118,203-205`, menu `pc/src/pc_settings_menu.c:258,320,390`), all under `[Audio]`:
    * `hrtf = 0` (default)
    * `hrtf_volume = 100`
    * `hrtf_elevation = 30` (% of real elevation)
    * `hrtf_interpolation = 1` (bilinear)
    * optional `hrtf_sofa = path`
20. Build: CMake already copies `pc/lib/steamaudio/phonon.dll` + `THIRDPARTY-STEAMAUDIO.md` (`pc/CMakeLists.txt` ~470-492, working-tree change). Only headers are needed at compile time (`pc/lib/steamaudio/phonon*.h`). No import lib is needed with `LoadLibrary`.

### 6.3 Buffer sizes

| Quantity | Value |
|---|---|
| Steam Audio frame (`IPLAudioSettings.frameSize`) | 200 samples (one engine update) |
| Steam Audio rate | 48000 nominal / 45714 effective |
| Apply calls per spatialized voice per audio frame | 4 |
| Internal mono samples per voice per audio frame | 800 |
| Output after INTERLEAVE per audio frame | 560 stereo @ 32 kHz (1120 s16 = `DAC_SIZE`) |
| Tap pool | 2 x 8 x 24 x (256 s16 + header), about 200 KB |
| Extra Acmds | <= 24x4 taps + 4 mixes = 100 per frame. Raise `NEOSTHREAD_ACMD_BUF_NUM` (`neosthread.c:18`) from 1600 to about 3072, or add an overflow guard. The current budget can already approach 1600 with 24 busy voices (~16 cmds x 24 x 4 = 1536) |
| CPU | worst case 24 x 4 x 57 = about 5.5k applies/s (200-sample frames, FFT 512). Typically fewer than 6 voices are positional |

Running Steam Audio at 32 kHz with a 140-sample frame is **not recommended**. The per-voice signal only exists at the internal rate inside rspsim, and you'd have to duplicate `Jac_Resample16` per voice.

### 6.4 Risks and pitfalls

1. **Forced mono on PC.** `pc_stubs.c:59` returns `OS_SOUND_MODE_MONO`, so `sAdo_SetOutMode` sets `AG.sound_mode = MONO` (`src/audio.c:143-151`, `game64.c_inc:3263-3276`, `sub_sys.c:51-53`). Non-HRTF sounds lose all panning (`channel.c:92-97`). Fix the stub (return 1) or verify with a log of `AG.sound_mode`. Don't gate HRTF on `sound_mode` without fixing this.
2. **Deferred execution.** Acmds run one `Neos_Update` later. Tap records must be double-buffered by task slot (`neosthread.c:26,34-44`), never global.
3. **Acmd overflow.** No bounds check on the 1600-entry `pc_task_buf`. The added commands raise the risk, so enlarge it.
4. **Reverb.** The sink approach keeps the original panned reverb send. Zeroing the dry gains would kill the reverb, because wet = dry x reverb in `rspsim.c:501-504`.
5. **Haas/WideLeft/strong flags** (HEADSET or stereo_effects subtracks) must be bypassed for spatialized voices (`driver.c:1212-1218,1235-1240,1355-1375`).
6. **Shared trigger slots.** SE 0..5 carry both UI and positional SEs, so the positional flag is per start. Slot stealing (`game64.c_inc:915-934`) and release tails can briefly take on a new direction. Smooth on the game side and use `IPL_HRTFINTERPOLATION_BILINEAR`.
7. **Listener model.** The mic is 240 units above and 77 south of the player, so ground sounds have strong negative elevation, and sounds on the player are "ahead" at about 252 units. Use attenuated elevation and spatialBlend ramps near the listener (blend = clamp(dist/100)). Camera yaw is fixed in most scenes, but use `camera.direction.y` anyway (museum rooms rotate the camera, see `Camera2NormalState_get` `m_camera2.c:924-956`).
8. **Front/back confusion** is inherent with a generic HRTF. Expose `hrtf_sofa` for custom HRTFs.
9. **Loudness balance.** The original center pan is 0.7027 per ear (`StereoLeft[64]`). Start the HRTF input gain around 0.7 and use `normType = RMS`. Saturating s16 adds can clip because HRTF ipsilateral gain is high, so leave headroom.
10. **Area sounds** (river 11, waves 28, waterfall 12) are approximated by points. Use a per-SE spatialBlend of about 0.6-0.8, or a direction lerp between the 2 nearest points.
11. **Rate mismatch.** Nominal 48 kHz vs effective 45.7 kHz shifts HRTF spectra by about 5%. Pass 45714 if `iplHRTFCreate` accepts it.
12. **32-bit MSVC DLL from MinGW.** Use stdcall typedefs and decorated `GetProcAddress` names. Any callbacks we hand to phonon (log/alloc) need `__stdcall __attribute__((force_align_arg_pointer))`. The DLL is 46 MB (imports only KERNEL32/ADVAPI32). Load it lazily, only when enabled, to save address space.
13. **Thread safety.** HRTF/effect creation is not thread-safe (`phonon.h` doc for `iplHRTFCreate`). Create once, apply only on the audio thread, release after the producer join.
14. **Opt-in guarantee.** With `hrtf=0`, no extra Acmds are emitted, `Nas_Synth_Envelope` is unchanged and the DLL is not loaded, so output is bit-identical to today.
15. **Spec change / reset** (`memory.c:893-952`, `Nas_SpecChange`) reinitializes channels. Handled by `needs_init` -> `iplBinauralEffectReset`.
16. **NES emulator** replaces the mix callback (`emusound.c:1827,1842`). The NEOS path is idle then, so this is a non-issue.
17. **Total latency** from a game command to the ear is about 6-8 audio frames: the build/exec lag, the cpubuf ring (`cpubuf.c`), dac double buffering (`aictrl.c:278-293`), the ~70 ms ring threshold and SDL's 512 samples. That's the same as for the existing pan, so the spatial update rate isn't worse than stereo.
