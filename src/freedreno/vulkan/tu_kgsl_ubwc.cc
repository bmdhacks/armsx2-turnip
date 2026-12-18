// SPDX-License-Identifier: MIT

#include <dlfcn.h>
#include <mutex>
#include <pthread.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>

#define __user
#include "msm_kgsl.h"

#include "tu_common.h"
#include "tu_kgsl_ubwc.h"
#include "freedreno_pm4.h"
#include "util/os_time.h"

namespace tu_ubwc {

namespace {

// A740 drivers sharing compressed images must agree on TP_UBWC_FLAG_HINT.
// The register loses its value on power collapse. Sample it immediately
// after a system GLES clear by submitting behind the clear's native fence.
struct reader {
   int fd;
   kgsl_drawctxt_create context = {};
   kgsl_gpumem_alloc_id bo = {};
   uint32_t *map = nullptr;
   static constexpr unsigned output = 64;

   ~reader()
   {
      if (context.drawctxt_id) {
         kgsl_drawctxt_destroy destroy = { .drawctxt_id = context.drawctxt_id };
         ioctl(fd, IOCTL_KGSL_DRAWCTXT_DESTROY, &destroy);
      }
      if (map)
         munmap(map, bo.mmapsize);
      if (bo.id) {
         kgsl_gpumem_free_id release = { .id = bo.id };
         ioctl(fd, IOCTL_KGSL_GPUMEM_FREE_ID, &release);
      }
   }

   bool init()
   {
      context.flags = KGSL_CONTEXT_SAVE_GMEM | KGSL_CONTEXT_NO_GMEM_ALLOC |
                      KGSL_CONTEXT_PREAMBLE;
      bo.size = getpagesize();
      if (ioctl(fd, IOCTL_KGSL_DRAWCTXT_CREATE, &context) ||
          ioctl(fd, IOCTL_KGSL_GPUMEM_ALLOC_ID, &bo) || !bo.gpuaddr ||
          bo.mmapsize < (output + 1) * sizeof(uint32_t))
         return false;

      void *ptr = mmap(nullptr, bo.mmapsize, PROT_READ | PROT_WRITE,
                       MAP_SHARED, fd, (off_t)bo.id * getpagesize());
      if (ptr == MAP_FAILED)
         return false;
      map = static_cast<uint32_t *>(ptr);
      const uint64_t address = bo.gpuaddr + output * sizeof(uint32_t);
      const uint32_t cmds[] = {
         pm4_pkt7_hdr(CP_WAIT_FOR_IDLE, 0),
         pm4_pkt7_hdr(CP_WAIT_FOR_ME, 0),
         pm4_pkt7_hdr(CP_REG_TO_MEM, 3),
         CP_REG_TO_MEM_0_REG(REG_A6XX_TPL1_DBG_ECO_CNTL1) | CP_REG_TO_MEM_0_CNT(1),
         uint32_t(address), uint32_t(address >> 32),
         pm4_pkt7_hdr(CP_WAIT_MEM_WRITES, 0),
         pm4_pkt7_hdr(CP_WAIT_FOR_IDLE, 0),
      };
      memcpy(map, cmds, sizeof(cmds));
      cmd.gpuaddr = bo.gpuaddr;
      cmd.size = sizeof(cmds);
      cmd.flags = KGSL_CMDLIST_IB;
      cmd.id = bo.id;
      return true;
   }

   kgsl_command_object cmd = {};

   bool read(int fence, uint32_t *word)
   {
      kgsl_cmd_syncpoint_fence wait_fd = { .fd = fence };
      kgsl_command_syncpoint sync = {
         .priv = uintptr_t(&wait_fd), .size = sizeof(wait_fd),
         .type = KGSL_CMD_SYNCPOINT_TYPE_FENCE,
      };
      kgsl_gpu_command job = {};
      job.flags = KGSL_CMDBATCH_SUBMIT_IB_LIST;
      job.cmdlist = uintptr_t(&cmd);
      job.cmdsize = sizeof(cmd);
      job.numcmds = 1;
      job.synclist = uintptr_t(&sync);
      job.syncsize = sizeof(sync);
      job.numsyncs = 1;
      job.context_id = context.drawctxt_id;
      volatile uint32_t *out = map + output;
      *out = ~0u;
      __sync_synchronize();
      if (ioctl(fd, IOCTL_KGSL_GPU_COMMAND, &job))
         return false;
      kgsl_device_waittimestamp_ctxtid wait = {
         .context_id = context.drawctxt_id, .timestamp = job.timestamp, .timeout = 100,
      };
      if (ioctl(fd, IOCTL_KGSL_DEVICE_WAITTIMESTAMP_CTXTID, &wait))
         return false;
      __sync_synchronize();
      *word = *out;
      return *word != ~0u;
   }
};

// Android can load Turnip in a namespace without access to the EGL loader.
// Keep these libraries optional even on builds that include the KGSL backend.
struct system_gl {
   static constexpr int extent = 512;
   void *egl = dlopen("libEGL.so", RTLD_NOW | RTLD_LOCAL);
   void *gles = dlopen("libGLESv2.so", RTLD_NOW | RTLD_LOCAL);
   EGLDisplay display = EGL_NO_DISPLAY;
   EGLContext context = EGL_NO_CONTEXT;
   EGLSurface surface = EGL_NO_SURFACE;

#define LOAD(lib, name)                                                       \
   decltype(&::name) name =                                                   \
      lib ? reinterpret_cast<decltype(&::name)>(dlsym(lib, #name)) : nullptr
   LOAD(egl, eglGetDisplay);
   LOAD(egl, eglInitialize);
   LOAD(egl, eglChooseConfig);
   LOAD(egl, eglCreateContext);
   LOAD(egl, eglCreatePbufferSurface);
   LOAD(egl, eglMakeCurrent);
   LOAD(egl, eglGetProcAddress);
   LOAD(egl, eglDestroyContext);
   LOAD(egl, eglDestroySurface);
   LOAD(egl, eglTerminate);
   LOAD(egl, eglReleaseThread);
   LOAD(gles, glGetString);
   LOAD(gles, glEnable);
   LOAD(gles, glScissor);
   LOAD(gles, glClearColor);
   LOAD(gles, glClear);
   LOAD(gles, glFlush);
   LOAD(gles, glReadPixels);
   LOAD(gles, glGetError);
#undef LOAD
   PFNEGLCREATESYNCKHRPROC create_sync = nullptr;
   PFNEGLDESTROYSYNCKHRPROC destroy_sync = nullptr;
   PFNEGLDUPNATIVEFENCEFDANDROIDPROC export_fd = nullptr;

   ~system_gl()
   {
      if (display != EGL_NO_DISPLAY) {
         eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
         if (surface != EGL_NO_SURFACE)
            eglDestroySurface(display, surface);
         if (context != EGL_NO_CONTEXT)
            eglDestroyContext(display, context);
         eglTerminate(display);
      }
      if (eglReleaseThread)
         eglReleaseThread();
      if (gles)
         dlclose(gles);
      if (egl)
         dlclose(egl);
   }

   bool init()
   {
      if (!eglGetDisplay || !eglInitialize || !eglChooseConfig || !eglCreateContext ||
          !eglCreatePbufferSurface || !eglMakeCurrent || !eglGetProcAddress ||
          !eglDestroyContext || !eglDestroySurface || !eglTerminate || !eglReleaseThread ||
          !glGetString || !glEnable || !glScissor || !glClearColor || !glClear ||
          !glFlush || !glReadPixels || !glGetError)
         return false;

      EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
      if (d == EGL_NO_DISPLAY || !eglInitialize(d, nullptr, nullptr))
         return false;
      display = d;
      const EGLint attrs[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE,
         EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE };
      const EGLint size[] = { EGL_WIDTH, extent, EGL_HEIGHT, extent, EGL_NONE };
      const EGLint version[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
      EGLConfig config;
      EGLint count;
      if (!eglChooseConfig(d, attrs, &config, 1, &count) || !count)
         return false;
      context = eglCreateContext(d, config, EGL_NO_CONTEXT, version);
      surface = eglCreatePbufferSurface(d, config, size);
      if (context == EGL_NO_CONTEXT || surface == EGL_NO_SURFACE ||
          !eglMakeCurrent(d, surface, surface, context))
         return false;
      const char *vendor = reinterpret_cast<const char *>(glGetString(GL_VENDOR));
      if (!vendor || strcmp(vendor, "Qualcomm"))
         return false;
      create_sync = reinterpret_cast<PFNEGLCREATESYNCKHRPROC>(eglGetProcAddress("eglCreateSyncKHR"));
      destroy_sync = reinterpret_cast<PFNEGLDESTROYSYNCKHRPROC>(eglGetProcAddress("eglDestroySyncKHR"));
      export_fd = reinterpret_cast<PFNEGLDUPNATIVEFENCEFDANDROIDPROC>(
         eglGetProcAddress("eglDupNativeFenceFDANDROID"));
      return create_sync && destroy_sync && export_fd;
   }

   bool sample(reader &gpu, unsigned red, uint32_t *value)
   {
      // Keep the GPU busy until the register read is queued. With only
      // 64 clears an S23 can go idle before every read, even at 1024x1024.
      glEnable(GL_SCISSOR_TEST);
      for (int row = 0; row < extent; row++) {
         const unsigned r = red ^ (row & 1);
         glScissor(0, row, extent, 1);
         glClearColor(r, 1 - r, 0, 1);
         glClear(GL_COLOR_BUFFER_BIT);
      }
      EGLSyncKHR sync = create_sync(display, EGL_SYNC_NATIVE_FENCE_ANDROID, nullptr);
      if (sync == EGL_NO_SYNC_KHR)
         return false;
      glFlush();
      int fence = export_fd(display, sync);
      bool ok = fence >= 0 && gpu.read(fence, value);
      if (fence >= 0)
         close(fence);
      destroy_sync(display, sync);
      if (!ok)
         return false;
      uint8_t pixel[4] = {};
      glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
      return glGetError() == GL_NO_ERROR && pixel[0] == 255 * red &&
             pixel[1] == 255 * (1 - red);
   }
};

struct probe {
   int fd;
   samples data;
   result hint = result::unknown;
   const char *stage = "thread";
};

thread_local bool probing;

void *
run(void *arg)
{
   probing = true;
   auto &p = *static_cast<probe *>(arg);
   system_gl gl;
   p.stage = "EGL";
   if (!gl.init())
      return nullptr;
   reader gpu = {p.fd};
   p.stage = "KGSL";
   if (!gpu.init())
      return nullptr;

   const int64_t deadline = os_time_get_nano() + 250000000;
   do {
      uint32_t word;
      p.stage = "read";
      if (!gl.sample(gpu, p.data.tries & 1, &word))
         break;
      p.stage = "samples";
      p.hint = p.data.add(word);
   } while (p.hint == result::pending && os_time_get_nano() < deadline);
   return nullptr;
}

} // namespace

bool
select_hint(int fd, bool fallback)
{
   // Keep the application's current EGL context and error state untouched.
   // A GLES implementation layered on Vulkan can re-enter device creation.
   if (probing)
      return fallback;
   static std::mutex lock;
   static result cached = result::unknown;
   std::lock_guard<std::mutex> guard(lock);
   if (cached == result::unknown) {
      const int64_t start = os_time_get_nano();
      probe p = {fd, {}};
      pthread_t worker;
      if (!pthread_create(&worker, nullptr, run, &p))
         pthread_join(worker, nullptr);

      const bool ok = p.hint == result::on || p.hint == result::off;
      mesa_logi("A740 UBWC hint %u (%s, %u samples, %lld us)",
                unsigned(ok ? p.hint == result::on : fallback),
                ok ? "system GLES" : p.stage, p.data.tries,
                (long long)((os_time_get_nano() - start) / 1000));
      if (ok)
         cached = p.hint;
   }
   return cached == result::unknown ? fallback : cached == result::on;
}

} // namespace tu_ubwc
