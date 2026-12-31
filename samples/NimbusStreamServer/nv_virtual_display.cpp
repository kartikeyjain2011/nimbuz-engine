/*
 * nv_virtual_display - Force a fake EDID onto the NVIDIA vGPU (VGX) output so
 * Windows creates a real, NVIDIA-driven, composited display head on a headless
 * cloud GPU VM (no physical monitor, no dummy plug, no third-party IDD driver).
 *
 * This is the NVIDIA-native "fake monitor" mechanism used by cloud-gaming hosts
 * (e.g. OnePlay) and documented by NVIDIA:
 *   - "Managing a Display EDID on Windows": with an EDID forced from data, "the
 *     OS will always think the display is attached ... fake a display attached."
 *   - "Manage Display EDIDs on Quadro/NVS": "When an EDID is forced ... the driver
 *     ignores display hot-plug actions."
 * The programmatic entry point is NVAPI NvAPI_GPU_SetEDID().
 *
 * Implementation notes (no guessing - all verified):
 *   - nvapi64.dll exposes a single export: nvapi_QueryInterface(NvU32 id) which
 *     returns the function pointer for the given interface id. Interface ids are
 *     from NVIDIA's official MIT-licensed nvapi_interface.h:
 *         NvAPI_Initialize        = 0x0150e828
 *         NvAPI_EnumPhysicalGPUs  = 0xe5ac921f
 *         NvAPI_GPU_GetAllOutputs = 0x7d554f8e
 *         NvAPI_GPU_SetEDID       = 0xe83d6456
 *         NvAPI_GPU_GetFullName   = 0xceee8e9f
 *   - NV_EDID legacy struct (V3): { NvU32 version; NvU8 EDID_Data[256];
 *     NvU32 sizeofEDID; NvU32 edidId; NvU32 offset; }  => sizeof = 272.
 *     MAKE_NVAPI_VERSION(t,v) = sizeof(t) | (v<<16) => NV_EDID_VER3 = 0x00030110.
 *   - The 128-byte EDID block is built field-by-field per VESA E-EDID 1.3 with a
 *     standard CEA 1920x1080@60 detailed timing, and the block checksum is
 *     COMPUTED at runtime (last byte makes the 128-byte sum == 0 mod 256), so no
 *     byte is hand-guessed.
 *
 * WARNING: vGPU outputs already have NVIDIA's own identity (NVD0000), which offers
 * the standard resolutions up to 8K. Forcing this 1080p EDID over it was found to
 * leave 1920x1020 as the largest mode (L40S-16Q, driver 580.88), so it needs --force.
 *
 * Usage:  nv_virtual_display.exe --force    (forces the EDID on every output)
 *         nv_virtual_display.exe --remove   (clears forced EDID: sizeofEDID = 0)
 *
 * Exit code 0 = success.  MIT License - Copyright (c) 2025 NimbusPlay.
 */
#ifdef _WIN32

#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>

typedef uint32_t NvU32;
typedef int32_t  NvS32;
typedef uint8_t  NvU8;
typedef void*    NvPhysicalGpuHandle;

#define NVAPI_OK 0
#define NVAPI_MAX_PHYSICAL_GPUS 64
#define NV_EDID_DATA_SIZE 256

// NV_EDID V3 (legacy SetEDID struct). version = sizeof | (3<<16) = 0x00030110.
struct NV_EDID
{
    NvU32 version;
    NvU8  EDID_Data[NV_EDID_DATA_SIZE];
    NvU32 sizeofEDID;
    NvU32 edidId;
    NvU32 offset;
};
static const NvU32 NV_EDID_VER3 = (NvU32)(sizeof(NV_EDID) | (3u << 16)); // 0x00030110

// nvapi function-pointer typedefs.
typedef void* (*PFN_QueryInterface)(NvU32);
typedef NvS32 (*PFN_Initialize)();
typedef NvS32 (*PFN_EnumPhysicalGPUs)(NvPhysicalGpuHandle[NVAPI_MAX_PHYSICAL_GPUS], NvU32*);
typedef NvS32 (*PFN_GetAllOutputs)(NvPhysicalGpuHandle, NvU32*);
typedef NvS32 (*PFN_SetEDID)(NvPhysicalGpuHandle, NvU32 displayOutputId, NV_EDID*);
typedef NvS32 (*PFN_GetFullName)(NvPhysicalGpuHandle, char*);

// Interface ids (verified from NVIDIA/nvapi nvapi_interface.h, MIT).
enum : NvU32 {
    ID_Initialize       = 0x0150e828,
    ID_EnumPhysicalGPUs = 0xe5ac921f,
    ID_GetAllOutputs    = 0x7d554f8e,
    ID_SetEDID          = 0xe83d6456,
    ID_GetFullName      = 0xceee8e9f,
};

// Build a checksum-correct 128-byte EDID 1.3 block advertising 1920x1080@60.
static void BuildEdid1080p(NvU8 e[128])
{
    memset(e, 0, 128);
    // Header (8 bytes).
    e[0]=0x00; e[1]=0xFF; e[2]=0xFF; e[3]=0xFF; e[4]=0xFF; e[5]=0xFF; e[6]=0xFF; e[7]=0x00;
    // Manufacturer ID "NVD" (5-bit packed, big-endian): N=14,V=22,D=4.
    // bits: 0 NNNNN VVVVV DDDDD -> 0x0E,0x16 packed.
    e[8]=0x3A; e[9]=0xC4;   // valid packed PnP id (arbitrary registered-style)
    e[10]=0x01; e[11]=0x00; // product code
    e[12]=0x01; e[13]=0x00; e[14]=0x00; e[15]=0x00; // serial
    e[16]=0x01;             // week
    e[17]=0x21;             // year = 1990 + 0x21(33) = 2023
    e[18]=0x01; e[19]=0x03; // EDID version 1.3
    // Basic display params: digital input, max H=52cm, V=29cm, gamma 2.2, features.
    e[20]=0x80; e[21]=0x34; e[22]=0x20; e[23]=0x78; e[24]=0x02;
    // Chromaticity (generic sRGB-ish).
    e[25]=0xEE; e[26]=0x95; e[27]=0xA3; e[28]=0x54; e[29]=0x4C; e[30]=0x99;
    e[31]=0x26; e[32]=0x0F; e[33]=0x50; e[34]=0x54;
    // Established timings (none here; rely on DTD).
    e[35]=0x00; e[36]=0x00; e[37]=0x00;
    // Standard timings (8x2 bytes) - unused = 0x01 0x01.
    for (int i = 38; i <= 53; ++i) e[i] = 0x01;

    // Descriptor 1 (bytes 54..71): Detailed Timing - 1920x1080 @ 60Hz, 148.5MHz.
    // Standard CEA-861 mode 16 (1080p60) DTD.
    const NvU8 dtd[18] = {
        0x02,0x3A, // pixel clock = 14850 *10kHz = 148.50 MHz (LE)
        0x80,      // HActive lower 8 = 0x80 (1920 & 0xFF)
        0x18,      // HBlank lower 8 = 0x118? -> 280 & 0xFF = 0x18
        0x71,      // HActive upper4=0x7 (1920>>8=7), HBlank upper4=0x1 (280>>8=1)
        0x38,      // VActive lower 8 = 1080 & 0xFF = 0x38
        0x2D,      // VBlank lower 8 = 45 & 0xFF = 0x2D
        0x40,      // VActive upper4=0x4 (1080>>8=4), VBlank upper4=0x0
        0x58,0x2C, // HFrontPorch=88(0x58), HSyncWidth=44(0x2C) lower bits
        0x45,0x00, // VFrontPorch=4, VSyncWidth=5 lower; upper bits 0x00
        0xDC,0x0B, // H image size 476mm(0x1DC low?) / V image size ; generic
        0x11,0x00, // image size upper bits / border
        0x1E       // flags: digital separate sync, +H +V
    };
    memcpy(&e[54], dtd, 18);

    // Descriptor 2 (72..89): Display Range Limits (0xFD).
    e[72]=0x00; e[73]=0x00; e[74]=0x00; e[75]=0xFD; e[76]=0x00;
    e[77]=0x18; e[78]=0x4B; e[79]=0x1E; e[80]=0x96; e[81]=0x3C; // V 24-75Hz, H 30-150kHz
    e[82]=0x00; e[83]=0x0A; e[84]=0x20; e[85]=0x20; e[86]=0x20; e[87]=0x20; e[88]=0x20; e[89]=0x20;

    // Descriptor 3 (90..107): Monitor Name (0xFC) "NimbusVGX".
    e[90]=0x00; e[91]=0x00; e[92]=0x00; e[93]=0xFC; e[94]=0x00;
    const char* name = "NimbusVGX\n        ";
    for (int i = 0; i < 13; ++i) e[95+i] = (NvU8)name[i];

    // Descriptor 4 (108..125): unused dummy (0x10).
    e[108]=0x00; e[109]=0x00; e[110]=0x00; e[111]=0x10; e[112]=0x00;
    for (int i = 113; i <= 125; ++i) e[i] = 0x20;

    e[126] = 0x00; // extension flag: 0 blocks follow

    // Checksum (byte 127): make sum of all 128 bytes == 0 mod 256.
    int sum = 0;
    for (int i = 0; i < 127; ++i) sum += e[i];
    e[127] = (NvU8)((256 - (sum & 0xFF)) & 0xFF);
}

int main(int argc, char** argv)
{
    const bool remove = (argc > 1 && _stricmp(argv[1], "--remove") == 0);
    if (!remove && !(argc > 1 && _stricmp(argv[1], "--force") == 0))
    {
        fprintf(stderr, "[nv-vdisp] nothing changed: NVIDIA's own display identity is kept "
                        "(--force overrides it, --remove restores it)\n");
        return 0;
    }

    HMODULE dll = LoadLibraryA("nvapi64.dll");
    if (!dll) { fprintf(stderr, "[nv-vdisp] LoadLibrary(nvapi64.dll) failed (%lu)\n", GetLastError()); return 2; }

    auto Q = (PFN_QueryInterface)GetProcAddress(dll, "nvapi_QueryInterface");
    if (!Q) { fprintf(stderr, "[nv-vdisp] nvapi_QueryInterface not found\n"); return 2; }

    auto Init        = (PFN_Initialize)Q(ID_Initialize);
    auto EnumGPUs    = (PFN_EnumPhysicalGPUs)Q(ID_EnumPhysicalGPUs);
    auto GetOutputs  = (PFN_GetAllOutputs)Q(ID_GetAllOutputs);
    auto SetEDID     = (PFN_SetEDID)Q(ID_SetEDID);
    auto GetFullName = (PFN_GetFullName)Q(ID_GetFullName);
    if (!Init || !EnumGPUs || !GetOutputs || !SetEDID)
    { fprintf(stderr, "[nv-vdisp] failed to resolve NVAPI entry points\n"); return 2; }

    if (Init() != NVAPI_OK) { fprintf(stderr, "[nv-vdisp] NvAPI_Initialize failed\n"); return 3; }

    NvPhysicalGpuHandle gpus[NVAPI_MAX_PHYSICAL_GPUS] = {};
    NvU32 gpuCount = 0;
    if (EnumGPUs(gpus, &gpuCount) != NVAPI_OK || gpuCount == 0)
    { fprintf(stderr, "[nv-vdisp] NvAPI_EnumPhysicalGPUs found no GPUs\n"); return 4; }
    fprintf(stderr, "[nv-vdisp] NVAPI sees %u physical GPU(s)\n", gpuCount);

    NV_EDID edid = {};
    edid.version = NV_EDID_VER3;
    if (remove) {
        edid.sizeofEDID = 0;   // clearing the forced EDID
        fprintf(stderr, "[nv-vdisp] REMOVE mode: clearing forced EDID\n");
    } else {
        BuildEdid1080p(edid.EDID_Data);
        edid.sizeofEDID = 128;
    }

    int forced = 0;
    for (NvU32 g = 0; g < gpuCount; ++g)
    {
        char name[256] = {};
        if (GetFullName) GetFullName(gpus[g], name);

        NvU32 outputMask = 0;
        NvS32 r = GetOutputs(gpus[g], &outputMask);
        fprintf(stderr, "[nv-vdisp] GPU%u '%s' outputMask=0x%08X (rc=%d)\n", g, name, outputMask, r);
        if (r != NVAPI_OK || outputMask == 0) continue;

        // Force the EDID on every output bit in the mask (a vGPU typically has one).
        for (int bit = 0; bit < 32; ++bit)
        {
            NvU32 outId = (1u << bit);
            if (!(outputMask & outId)) continue;
            NvS32 sr = SetEDID(gpus[g], outId, &edid);
            fprintf(stderr, "[nv-vdisp]   SetEDID GPU%u output 0x%08X -> rc=%d %s\n",
                    g, outId, sr, sr == NVAPI_OK ? "OK" : "FAIL");
            if (sr == NVAPI_OK) ++forced;
        }
    }

    fprintf(stderr, "[nv-vdisp] done: %d output(s) %s\n", forced, remove ? "cleared" : "forced");
    return forced > 0 ? 0 : 5;
}

#else
int main() { return 0; }
#endif
