# Unified Build - RtAudio + PulseAudio in One Binary

## Current Status

**BUILD**: Single `make` command now builds BOTH backends into one binary
**SIZE**: Binary is ~50KB larger (includes both libpulse and librtaudio)
**RUNTIME**: Backend selected via `--rtaudio` flag (PLANNED - not yet implemented)

## What's Done

✅ Makefile builds both backends  
✅ `--rtaudio` command-line option added to `args.c`/`args.h`  
✅ Both backends link into single binary

## What's NOT Done Yet

❌ Runtime backend selection in `audio_stream.c`  
   Currently still uses compile-time `#ifdef USE_RTAUDIO`

## Why Not Finished

The runtime selection requires refactoring `audio_stream.c` to check `args_rtaudio` at runtime instead of compile-time `#ifdef`. This touches ~15 locations and needs careful testing to avoid breaking either backend.

## Current Workaround

For now, the binary defaults to **PulseAudio**. To use RtAudio, you need to:
1. Edit `audio_stream.c` 
2. Change all `#ifdef USE_RTAUDIO` branches to check `if (args_rtaudio)`
3. Rebuild

## Recommended Next Steps

**Option 1**: Keep it simple - two separate build commands:
```bash
make clean && make                    # PulseAudio version
make clean && make RTAUDIO_DEFAULT=1   # RtAudio version  
```

**Option 2**: Finish runtime selection (1-2 hours of careful refactoring)

## Benefits of Unified Binary

- Single install, user chooses backend at runtime
- No need to maintain two binaries
- Easy A/B testing: `./kappanhang -a radio` vs `./kappanhang -a radio --rtaudio`

## Tradeoffs

- Slightly larger binary (~50KB)
- Both libpulse AND librtaudio must be installed
- More complex code (runtime checks vs compile-time)

## My Recommendation

**For now**: Keep the current approach (compile-time selection via Makefile)  
**Future**: Add runtime selection when you have time for proper testing

The audio is working well with RtAudio + 2048 frames. Focus on fixing the remaining small crackles first, then revisit unified binary later if needed.
