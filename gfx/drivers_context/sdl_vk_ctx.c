/*  RetroArch - A frontend for libretro.
 *  Copyright (C) 2010-2014 - Hans-Kristian Arntzen
 *  Copyright (C) 2011-2017 - Daniel De Matteis
 *
 *  RetroArch is free software: you can redistribute it and/or modify it under the terms
 *  of the GNU General Public License as published by the Free Software Found-
 *  ation, either version 3 of the License, or (at your option) any later version.
 *
 *  RetroArch is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 *  without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR
 *  PURPOSE.  See the GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along with RetroArch.
 *  If not, see <http://www.gnu.org/licenses/>.
 */

#ifdef HAVE_CONFIG_H
#include "../../config.h"
#endif

#include <string.h>

#include <retro_timers.h>

#include "../../configuration.h"
#include "../../verbosity.h"
#include "../common/sdl2_common.h"
#include "../common/vulkan_common.h"
#include "../video_driver.h"

#include "SDL.h"
#include "SDL_vulkan.h"

typedef struct gfx_ctx_sdl_vk_data
{
   gfx_ctx_vulkan_data_t vk;
   SDL_Window *win;
   const char **extensions;
   unsigned width;
   unsigned height;
   unsigned new_width;
   unsigned new_height;
   int swap_interval;
   bool resized;
   bool subsystem_inited;
   bool vulkan_loaded;
} gfx_ctx_sdl_vk_data_t;

static void gfx_ctx_sdl_vk_set_handles(SDL_Window *win)
{
#if defined(_WIN32)
   sdl2_set_handles(win, RARCH_DISPLAY_WIN32);
#elif defined(HAVE_COCOA)
   sdl2_set_handles(win, RARCH_DISPLAY_OSX);
#else
   const char *video_driver = NULL;
#if defined(HAVE_X11) || defined(HAVE_WAYLAND)
   video_driver = SDL_GetCurrentVideoDriver();
#endif
#ifdef HAVE_X11
   if (video_driver && strcmp(video_driver, "x11") == 0)
      sdl2_set_handles(win, RARCH_DISPLAY_X11);
   else
#endif
#ifdef HAVE_WAYLAND
   if (video_driver && strcmp(video_driver, "wayland") == 0)
      sdl2_set_handles(win, RARCH_DISPLAY_WAYLAND);
   else
#endif
      sdl2_set_handles(win, RARCH_DISPLAY_NONE);
#endif
}

static bool gfx_ctx_sdl_vk_load_vulkan(gfx_ctx_sdl_vk_data_t *sdl)
{
   if (SDL_Vulkan_LoadLibrary(NULL) == 0)
   {
      sdl->vulkan_loaded = true;
      return true;
   }

#ifdef __APPLE__
   if (SDL_Vulkan_LoadLibrary("@rpath/MoltenVK.framework/MoltenVK") == 0)
   {
      sdl->vulkan_loaded = true;
      return true;
   }

   if (SDL_Vulkan_LoadLibrary("MoltenVK.framework/MoltenVK") == 0)
   {
      sdl->vulkan_loaded = true;
      return true;
   }

   if (SDL_Vulkan_LoadLibrary("MoltenVK") == 0)
   {
      sdl->vulkan_loaded = true;
      return true;
   }
#endif

   RARCH_WARN("[SDL Vulkan] Failed to load Vulkan library: %s.\n", SDL_GetError());
   return false;
}

static void gfx_ctx_sdl_vk_destroy(void *data)
{
   gfx_ctx_sdl_vk_data_t *sdl = (gfx_ctx_sdl_vk_data_t*)data;

   if (!sdl)
      return;

   vulkan_context_destroy(&sdl->vk, sdl->vk.vk_surface != VK_NULL_HANDLE);
   if (sdl->vk.context.queue_lock)
      slock_free(sdl->vk.context.queue_lock);

   free((void*)sdl->extensions);

   if (sdl->win)
      SDL_DestroyWindow(sdl->win);

   if (sdl->vulkan_loaded)
      SDL_Vulkan_UnloadLibrary();

   if (sdl->subsystem_inited)
      SDL_QuitSubSystem(SDL_INIT_VIDEO);

   free(sdl);
}

static void *gfx_ctx_sdl_vk_init(void *video_driver)
{
   unsigned extension_count        = 0;
   uint32_t sdl_subsystem_flags    = SDL_WasInit(0);
   gfx_ctx_sdl_vk_data_t *sdl      = (gfx_ctx_sdl_vk_data_t*)
      calloc(1, sizeof(*sdl));

   if (!sdl)
      return NULL;

   if ((sdl_subsystem_flags & SDL_INIT_VIDEO) == 0)
   {
      if (SDL_InitSubSystem(SDL_INIT_VIDEO) < 0)
      {
         RARCH_WARN("[SDL Vulkan] Failed to initialize SDL video: %s.\n",
               SDL_GetError());
         goto error;
      }
      sdl->subsystem_inited = true;
   }

   if (!gfx_ctx_sdl_vk_load_vulkan(sdl))
      goto error;

   if (!SDL_Vulkan_GetInstanceExtensions(NULL, &extension_count, NULL))
   {
      RARCH_WARN("[SDL Vulkan] Failed to query Vulkan instance extensions: %s.\n",
            SDL_GetError());
      goto error;
   }

   if (extension_count)
   {
      sdl->extensions = (const char**)calloc(extension_count,
            sizeof(*sdl->extensions));
      if (!sdl->extensions)
         goto error;

      if (!SDL_Vulkan_GetInstanceExtensions(NULL, &extension_count,
               sdl->extensions))
      {
         RARCH_WARN("[SDL Vulkan] Failed to get Vulkan instance extensions: %s.\n",
               SDL_GetError());
         goto error;
      }
   }

   sdl->vk.context_extensions      = sdl->extensions;
   sdl->vk.context_extension_count = extension_count;

   if (!vulkan_context_init(&sdl->vk, VULKAN_WSI_NONE))
      goto error;

   RARCH_LOG("[SDL Vulkan] SDL %i.%i.%i Vulkan context driver initialized.\n",
         SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_PATCHLEVEL);

   return sdl;

error:
   gfx_ctx_sdl_vk_destroy(sdl);
   return NULL;
}

static enum gfx_ctx_api gfx_ctx_sdl_vk_get_api(void *data)
{
   return GFX_CTX_VULKAN_API;
}

static bool gfx_ctx_sdl_vk_bind_api(void *data,
      enum gfx_ctx_api api, unsigned major, unsigned minor)
{
   return (api == GFX_CTX_VULKAN_API);
}

static void gfx_ctx_sdl_vk_swap_interval(void *data, int swap_interval)
{
   gfx_ctx_sdl_vk_data_t *sdl = (gfx_ctx_sdl_vk_data_t*)data;

   if (sdl->swap_interval != swap_interval)
   {
      RARCH_LOG("[SDL Vulkan] Setting swap interval: %u.\n", swap_interval);
      sdl->swap_interval = swap_interval;
      if (sdl->vk.swapchain)
         sdl->vk.flags |= VK_DATA_FLAG_NEED_NEW_SWAPCHAIN;
   }
}

static void gfx_ctx_sdl_vk_get_video_size(void *data,
      unsigned *width, unsigned *height)
{
   gfx_ctx_sdl_vk_data_t *sdl = (gfx_ctx_sdl_vk_data_t*)data;

   if (!sdl)
      return;

   *width  = sdl->width;
   *height = sdl->height;

   if (sdl->win)
   {
      int drawable_width  = 0;
      int drawable_height = 0;
      SDL_Vulkan_GetDrawableSize(sdl->win, &drawable_width, &drawable_height);
      if (drawable_width > 0 && drawable_height > 0)
      {
         *width  = (unsigned)drawable_width;
         *height = (unsigned)drawable_height;
      }
   }
   else
   {
      SDL_DisplayMode mode = {0};
      settings_t *settings = config_get_ptr();
      int display          = settings->uints.video_monitor_index;
      if (SDL_GetCurrentDisplayMode(display, &mode) < 0)
         RARCH_WARN("[SDL Vulkan] Failed to get display #%i mode: %s.\n",
               display, SDL_GetError());
      else
      {
         *width  = mode.w;
         *height = mode.h;
      }
   }
}

static bool gfx_ctx_sdl_vk_set_video_mode(void *data,
      unsigned width, unsigned height,
      bool fullscreen)
{
   unsigned fsflag              = 0;
   VkSurfaceKHR surface         = VK_NULL_HANDLE;
   gfx_ctx_sdl_vk_data_t *sdl   = (gfx_ctx_sdl_vk_data_t*)data;
   settings_t *settings         = config_get_ptr();
   bool windowed_fullscreen     = settings->bools.video_windowed_fullscreen;
   unsigned video_monitor_index = settings->uints.video_monitor_index;

   if (fullscreen)
   {
      if (windowed_fullscreen)
         fsflag = SDL_WINDOW_FULLSCREEN_DESKTOP;
      else
         fsflag = SDL_WINDOW_FULLSCREEN;
   }

   if (sdl->win)
   {
      SDL_SetWindowSize(sdl->win, width, height);
      if (fullscreen)
         SDL_SetWindowFullscreen(sdl->win, fsflag);
   }
   else
   {
      unsigned display = video_monitor_index;
      sdl->win = SDL_CreateWindow("RetroArch",
            SDL_WINDOWPOS_UNDEFINED_DISPLAY(display),
            SDL_WINDOWPOS_UNDEFINED_DISPLAY(display),
            width, height,
            SDL_WINDOW_VULKAN | SDL_WINDOW_ALLOW_HIGHDPI |
            SDL_WINDOW_RESIZABLE | fsflag);
   }

   if (!sdl->win)
   {
      RARCH_WARN("[SDL Vulkan] Failed to create SDL window: %s.\n",
            SDL_GetError());
      return false;
   }

   gfx_ctx_sdl_vk_set_handles(sdl->win);
   gfx_ctx_sdl_vk_get_video_size(data, &sdl->width, &sdl->height);

   if (!SDL_Vulkan_CreateSurface(sdl->win, sdl->vk.context.instance, &surface))
   {
      RARCH_WARN("[SDL Vulkan] Failed to create Vulkan surface: %s.\n",
            SDL_GetError());
      return false;
   }

   if (!vulkan_surface_create_external(&sdl->vk, surface,
            sdl->width, sdl->height, sdl->swap_interval))
   {
      RARCH_ERR("[SDL Vulkan] Failed to initialize Vulkan surface.\n");
      return false;
   }

   RARCH_LOG("[SDL Vulkan] Window size: %ux%u.\n", sdl->width, sdl->height);
   return true;
}

static void gfx_ctx_sdl_vk_check_window(void *data, bool *quit,
      bool *resize, unsigned *width, unsigned *height)
{
   SDL_Event event;
   gfx_ctx_sdl_vk_data_t *sdl = (gfx_ctx_sdl_vk_data_t*)data;

   SDL_PumpEvents();

   *quit   = false;
   *resize = (sdl->vk.flags & VK_DATA_FLAG_NEED_NEW_SWAPCHAIN) ? true : false;

   while (SDL_PeepEvents(&event, 1,
            SDL_GETEVENT, SDL_QUIT, SDL_WINDOWEVENT) > 0)
   {
      switch (event.type)
      {
         case SDL_QUIT:
         case SDL_APP_TERMINATING:
            *quit = true;
            break;
         case SDL_WINDOWEVENT:
            switch (event.window.event)
            {
               case SDL_WINDOWEVENT_CLOSE:
                  *quit = true;
                  break;
               case SDL_WINDOWEVENT_RESIZED:
               case SDL_WINDOWEVENT_SIZE_CHANGED:
                  sdl->resized = true;
                  break;
               default:
                  break;
            }
            break;
         default:
            break;
      }
   }

   if (sdl->resized)
   {
      gfx_ctx_sdl_vk_get_video_size(data, &sdl->new_width, &sdl->new_height);
      *width       = sdl->new_width;
      *height      = sdl->new_height;
      *resize      = true;
      sdl->resized = false;
   }
}

static bool gfx_ctx_sdl_vk_set_resize(void *data,
      unsigned width, unsigned height)
{
   gfx_ctx_sdl_vk_data_t *sdl = (gfx_ctx_sdl_vk_data_t*)data;

   gfx_ctx_sdl_vk_get_video_size(data, &sdl->width, &sdl->height);
   RARCH_LOG("[SDL Vulkan] Resizing to %ux%u.\n", sdl->width, sdl->height);

   if (!vulkan_create_swapchain(&sdl->vk,
            sdl->width, sdl->height, sdl->swap_interval))
   {
      RARCH_ERR("[SDL Vulkan] Failed to update swapchain.\n");
      return false;
   }

   if (sdl->vk.flags & VK_DATA_FLAG_CREATED_NEW_SWAPCHAIN)
      vulkan_acquire_next_image(&sdl->vk);
   sdl->vk.context.flags |=  VK_CTX_FLAG_INVALID_SWAPCHAIN;
   sdl->vk.flags         &= ~VK_DATA_FLAG_NEED_NEW_SWAPCHAIN;

   return true;
}

static bool gfx_ctx_sdl_vk_has_focus(void *data)
{
   gfx_ctx_sdl_vk_data_t *sdl = (gfx_ctx_sdl_vk_data_t*)data;
   unsigned flags             = SDL_WINDOW_INPUT_FOCUS | SDL_WINDOW_MOUSE_FOCUS;

   if (!sdl || !sdl->win)
      return true;

   return (SDL_GetWindowFlags(sdl->win) & flags) == flags;
}

static bool gfx_ctx_sdl_vk_suppress_screensaver(void *data, bool enable)
{
   if (enable)
      SDL_DisableScreenSaver();
   else
      SDL_EnableScreenSaver();

   return true;
}

static void gfx_ctx_sdl_vk_swap_buffers(void *data)
{
   gfx_ctx_sdl_vk_data_t *sdl = (gfx_ctx_sdl_vk_data_t*)data;

   if (sdl->vk.context.flags & VK_CTX_FLAG_HAS_ACQUIRED_SWAPCHAIN)
   {
      sdl->vk.context.flags &= ~VK_CTX_FLAG_HAS_ACQUIRED_SWAPCHAIN;
      if (sdl->vk.swapchain == VK_NULL_HANDLE)
         retro_sleep(10);
      else
         vulkan_present(&sdl->vk, sdl->vk.context.current_swapchain_index);
   }

   vulkan_acquire_next_image(&sdl->vk);
}

static void gfx_ctx_sdl_vk_input_driver(void *data,
      const char *name,
      input_driver_t **input, void **input_data)
{
   *input      = NULL;
   *input_data = NULL;
}

static void gfx_ctx_sdl_vk_update_title(void *data)
{
   char title[128];
   gfx_ctx_sdl_vk_data_t *sdl = (gfx_ctx_sdl_vk_data_t*)data;

   title[0] = '\0';
   video_driver_get_window_title(title, sizeof(title));

   if (sdl && sdl->win && title[0])
      SDL_SetWindowTitle(sdl->win, title);
}

static gfx_ctx_proc_t gfx_ctx_sdl_vk_get_proc_address(const char *symbol)
{
   return NULL;
}

static void gfx_ctx_sdl_vk_show_mouse(void *data, bool state)
{
   SDL_ShowCursor(state);
}

static uint32_t gfx_ctx_sdl_vk_get_flags(void *data)
{
   uint32_t flags = 0;

#if defined(HAVE_SLANG) && defined(HAVE_SPIRV_CROSS)
   BIT32_SET(flags, GFX_CTX_FLAGS_SHADERS_SLANG);
#endif

   return flags;
}

static void gfx_ctx_sdl_vk_set_flags(void *data, uint32_t flags) { }
static void gfx_ctx_sdl_vk_bind_hw_render(void *data, bool enable) { }

static void *gfx_ctx_sdl_vk_get_context_data(void *data)
{
   gfx_ctx_sdl_vk_data_t *sdl = (gfx_ctx_sdl_vk_data_t*)data;
   return &sdl->vk.context;
}

const gfx_ctx_driver_t gfx_ctx_sdl_vk = {
   gfx_ctx_sdl_vk_init,
   gfx_ctx_sdl_vk_destroy,
   gfx_ctx_sdl_vk_get_api,
   gfx_ctx_sdl_vk_bind_api,
   gfx_ctx_sdl_vk_swap_interval,
   gfx_ctx_sdl_vk_set_video_mode,
   gfx_ctx_sdl_vk_get_video_size,
   NULL,                                     /* get_refresh_rate */
   NULL,                                     /* get_video_output_size */
   NULL,                                     /* get_video_output_prev */
   NULL,                                     /* get_video_output_next */
   NULL,                                     /* get_metrics */
   NULL,                                     /* translate_aspect */
   gfx_ctx_sdl_vk_update_title,
   gfx_ctx_sdl_vk_check_window,
   gfx_ctx_sdl_vk_set_resize,
   gfx_ctx_sdl_vk_has_focus,
   gfx_ctx_sdl_vk_suppress_screensaver,
   true,                                     /* has_windowed */
   gfx_ctx_sdl_vk_swap_buffers,
   gfx_ctx_sdl_vk_input_driver,
   gfx_ctx_sdl_vk_get_proc_address,
   NULL,
   NULL,
   gfx_ctx_sdl_vk_show_mouse,
   "sdl_vk",
   gfx_ctx_sdl_vk_get_flags,
   gfx_ctx_sdl_vk_set_flags,
   gfx_ctx_sdl_vk_bind_hw_render,
   gfx_ctx_sdl_vk_get_context_data,
   NULL,                                     /* make_current */
   NULL,                                     /* create_surface */
   NULL                                      /* destroy_surface */
};
