# TheRock nightly on StudyPC, 26 November 2026

The Windows `gfx120X` package supplied by Lee is installed at `C:\TheRock\10.3.0a20261126\windows-gfx120X`. The previous 10.2.0 SDK at `C:\TheRock\build` continues to serve the earlier timing series. The new SDK reports HIP 7.18.26472-a1a7dcab0d and AMD Clang 24.0.0git. The discrete RX 9070 XT reports `gfx1201` and the integrated GPU reports `gfx1036`. Separate Windows and Linux archives for the other target family are also available on StudyPC.

The experimental HyperRoute executable, HIP module and launcher are in `C:\TheRock\HyperRoute\20261126-gfx1201`. The Release build uses the [static via-owner experiment](../via-owners/README.md), host Clang 23.1.6, the nightly AMD device compiler and `--offload-arch=gfx1201`. During a live route, Windows reported that the executable loaded its sibling HIP engine, HIP runtime and compiler-support DLL. Both runtime DLLs match the SDK copies by SHA-256.

In PowerShell on StudyPC:

```powershell
& 'C:\TheRock\HyperRoute\20261126-gfx1201\hyperroute-hip.cmd' --version
& 'C:\TheRock\HyperRoute\20261126-gfx1201\enable-sdk.ps1'
hipcc --version
```

The launcher selects HIP for the invocation. The SDK script configures the x64 Visual Studio compiler environment and the nightly SDK for the current PowerShell process. A standalone program compiled in a fresh shell with `hipcc --offload-arch=gfx1201` ran a kernel on the RX 9070 XT and checked all 1,025 returned values. On this machine device 0 is the integrated GPU. The example discovers the target by architecture.

The six native engine fixture batches matched the CPU bit for bit. Complete ecc83-pp, StickHub and video routes matched the independent scalar canonical sessions and non-time work on the saved DSNs and project rules. Video retained 715,034,267 expansions, 37,011 searches and 1,347 of 1,458 connections. These runs qualify the installation for correctness. A performance comparison requires interleaving the two pinned toolchains. [Build log, binary pins, loaded module paths, SDK smoke source, verification journals, reports and sessions](studypc-verification.zip)
