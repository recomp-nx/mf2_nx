// mf2_nx (2026-12-13): Mafia II links Direct3D (XDK 2.0.9328) into two of its modules, each with its own copy of the
// library's code and globals: Mafia2LoaderLib.xex (base 0x83000000) and Mafia2_ReleaseDLL.xex (base 0x88000000, the
// game). Both create a device (the loader's Direct3D_CreateDevice is called from sub_83091BA0, the game's from
// sub_88782108, a virtual method). Renut's hooks are on both copies: a hook says which copy it is on (Scope, from
// MF2_RENUT_HOOK_IN), and the hook code takes that copy's functions and import slots from its Module. Code that runs
// outside a hook (the vblank thread) takes the module of the device that exists (DeviceModule, set at its creation).
// Renut keeps one device: a second one created while the first lives is reported (Direct3D_CreateDevice_hook).
//
// Every address below came from FF XIII's (the same XDK) through tools/match_functions.py on the title update's images
// (FF XIII -> the module: "unique" shape matches), and was checked in the disassembly; the import
// slots and XMemFree from the instructions that use them in the matched functions.
#pragma once

#include <cstdint>

#include <rex/ppc/func.h>

// The loader's copy (Mafia2LoaderLib.xex).
REX_EXTERN(__imp__sub_830A7520);  // CDevice constructor
REX_EXTERN(__imp__sub_830A4C38);  // ring = side buffer
REX_EXTERN(__imp__sub_830B6B18);  // D3D::XenonGpu_Initialize
REX_EXTERN(__imp__sub_830A7088);  // D3D::InitializePresentationParameters
REX_EXTERN(__imp__sub_830A6E20);  // D3D::InitializeApiState
REX_EXTERN(__imp__sub_8309F140);  // D3D::ResetAllState(CDevice*, BOOL)
REX_EXTERN(__imp__sub_8309B1D8);  // D3DDevice_UnsetAll
REX_EXTERN(__imp__sub_830A95D0);  // D3DDevice_SetPredication
REX_EXTERN(__imp__sub_8309B650);  // the vblank interrupt's handler
REX_EXTERN(__imp__sub_830A0DB0);  // D3DDevice_ClearF
REX_EXTERN(__imp__sub_830B1240);  // D3DDevice_Resolve
REX_EXTERN(__imp__sub_830A1F30);  // D3DResource_Destroy
REX_EXTERN(__imp__sub_8321F358);  // XMemFree (the thunk D3D calls)
REX_EXTERN(__imp__sub_830A8CB0);  // XGRegisterVertexShader
REX_EXTERN(__imp__sub_830A8458);  // XGRegisterPixelShader
// The game's copy (Mafia2_ReleaseDLL.xex).
REX_EXTERN(__imp__sub_88D7A780);  // CDevice constructor
REX_EXTERN(__imp__sub_88D76BC8);  // ring = side buffer
REX_EXTERN(__imp__sub_88D781F8);  // D3D::XenonGpu_Initialize
REX_EXTERN(__imp__sub_88D7A2E8);  // D3D::InitializePresentationParameters
REX_EXTERN(__imp__sub_88D7A080);  // D3D::InitializeApiState
REX_EXTERN(__imp__sub_881395D8);  // D3D::ResetAllState(CDevice*, BOOL)
REX_EXTERN(__imp__sub_88D71760);  // D3DDevice_UnsetAll
REX_EXTERN(__imp__sub_881959F0);  // D3DDevice_SetPredication
REX_EXTERN(__imp__sub_88D761F0);  // the vblank interrupt's handler
REX_EXTERN(__imp__sub_8817B3F8);  // D3DDevice_ClearF
REX_EXTERN(__imp__sub_8816C048);  // D3DDevice_Resolve
REX_EXTERN(__imp__sub_88D77D58);  // D3DResource_Destroy
REX_EXTERN(__imp__sub_8819FF98);  // XMemFree (the thunk D3D calls)
REX_EXTERN(__imp__sub_88D76038);  // XGRegisterVertexShader
REX_EXTERN(__imp__sub_88D75AB0);  // XGRegisterPixelShader

namespace mf2::renut_gpu::d3d_module {

enum Id : int { kLoader = 0, kRelease = 1, kCount = 2 };

struct Module {
  const char *name;
  uint32_t vd_global_device_slot;  // the module's import of VdGlobalDevice (the title's; +4: VdGlobalXamDevice)
  uint32_t global_qword_va;        // the qword the CDevice constructor copies into each device (not used by Renut)
  PPCFunc *cdevice_ctor, *ring_side_buffer, *xenon_gpu_initialize, *init_presentation_parameters, *init_api_state,
      *reset_all_state, *unset_all, *set_predication, *vblank_handler, *clearf, *resolve, *begin_tiling, *end_tiling,
      *resource_destroy, *xmem_free, *register_vertex_shader, *register_pixel_shader;
};

// FF XIII's D3DDevice_BeginTiling / EndTiling (0x826D27A0 / 0x826D2B10) have no match in either module (not hooked:
// the game does not use predicated tiling through them), so their entries are null.
inline const Module kModules[kCount] = {
    {"Mafia2LoaderLib", 0x83000720u, 0x833008E8u, __imp__sub_830A7520, __imp__sub_830A4C38, __imp__sub_830B6B18,
     __imp__sub_830A7088, __imp__sub_830A6E20, __imp__sub_8309F140, __imp__sub_8309B1D8, __imp__sub_830A95D0,
     __imp__sub_8309B650, __imp__sub_830A0DB0, __imp__sub_830B1240, nullptr, nullptr, __imp__sub_830A1F30,
     __imp__sub_8321F358, __imp__sub_830A8CB0, __imp__sub_830A8458},
    {"Mafia2_ReleaseDLL", 0x88000544u, 0x8909AC60u, __imp__sub_88D7A780, __imp__sub_88D76BC8, __imp__sub_88D781F8,
     __imp__sub_88D7A2E8, __imp__sub_88D7A080, __imp__sub_881395D8, __imp__sub_88D71760, __imp__sub_881959F0,
     __imp__sub_88D761F0, __imp__sub_8817B3F8, __imp__sub_8816C048, nullptr, nullptr, __imp__sub_88D77D58,
     __imp__sub_8819FF98, __imp__sub_88D76038, __imp__sub_88D75AB0},
};

// The module of the device that exists (the game's until one is made).
inline Id g_device_module = kRelease;
inline thread_local int t_current = -1;

inline const Module &DeviceModule() { return kModules[g_device_module]; }
inline Id CurrentId() { return t_current >= 0 ? Id(t_current) : g_device_module; }
// The module whose hook runs on this thread, else the device's.
inline const Module &Current() { return kModules[CurrentId()]; }

// Set by MF2_RENUT_HOOK_IN for the hook's body; nests.
class Scope {
 public:
  explicit Scope(Id id) : previous_(t_current) { t_current = int(id); }
  ~Scope() { t_current = previous_; }
  Scope(const Scope &) = delete;
  Scope &operator=(const Scope &) = delete;

 private:
  int previous_;
};

}  // namespace mf2::renut_gpu::d3d_module
