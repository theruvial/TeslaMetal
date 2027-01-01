/*
 * Interface between the «tesla» driver and the kernel that owns the GeForce (2026-12-24).
 * The driver is being ported to macOS, where nouveau does not exist: everything the callers ask of the kernel
 * goes through these calls, so a backend can be swapped without touching them.
 *   tvk_drm.c             Linux, nouveau classic interface (GEM_NEW / GEM_PUSHBUF)
 *   tvk_platform_iokit.c  macOS, not implemented: every call fails
 * Names and semantics follow the old tvk_drm.h. Functions returning int give 0 or a negative errno.
 * No libdrm, Linux or Mesa header may be included here.
 * SPDX-License-Identifier: MIT
 */
#ifndef TVK_PLATFORM_H
#define TVK_PLATFORM_H

/* Outside the errno range. Only a confirmed reset can retire failed work. */
#define TVK_NEEDS_SETUP (-10002)
#define TVK_BATCH_FAILED (-10001)

#include <stdbool.h>
#include <stdint.h>

/* An open GPU. Linux: the render node file descriptor. macOS: meant to hold the io_connect_t. */
typedef intptr_t tvk_dev_t;

/* Where a buffer lives. Same bit values as NOUVEAU_GEM_DOMAIN_* (checked in tvk_drm.c). */
#define TVK_DOMAIN_VRAM (1u << 1)
#define TVK_DOMAIN_GART (1u << 2)
/* Internal only. The wire domain remains GART with TVK_BUF_SYSTEM. */
#define TVK_DOMAIN_SYSTEM (1u << 3)
#define TVK_PARAM_SYSTEM_SIZE 0x100u

/* Questions for tvk_platform_getparam. Same numbers as NOUVEAU_GETPARAM_* (checked in tvk_drm.c). */
#define TVK_PARAM_FB_SIZE       8
#define TVK_PARAM_AGP_SIZE      9
#define TVK_PARAM_CHIPSET_ID    11
#define TVK_PARAM_GRAPH_UNITS   13
#define TVK_PARAM_VRAM_BAR_SIZE 18

/* What discovery says about one GPU */
struct tvk_platform_info {
   char path[64];                      /* what tvk_platform_open takes */
   uint32_t pci_device;
   uint16_t pci_domain;
   uint8_t pci_bus, pci_dev, pci_func;
   uint32_t render_major, render_minor; /* VkPhysicalDeviceDrmPropertiesEXT; 0 where there is no DRM */
};

/* Calls found() for each GPU the backend can see. Linux returns -ENOTSUP: Mesa enumerates DRM devices itself. */
int tvk_platform_enumerate(int (*found)(const void *candidate, void *ctx), void *ctx);
/* Is this candidate (Linux: drmDevicePtr) a GPU of vendor_id that the backend can drive? 0: yes, dev is left
 * open and the caller closes it. Negative: no, nothing is left open. */
int tvk_platform_probe(const void *candidate, uint16_t vendor_id, struct tvk_platform_info *info, tvk_dev_t *dev);
int tvk_platform_open(const char *path, tvk_dev_t *dev);
void tvk_platform_close(tvk_dev_t dev);
int tvk_platform_getparam(tvk_dev_t dev, uint64_t param, uint64_t *value);

/* Memoria de la gráfica (un «buffer object» del kernel) */
struct tvk_bo {
   uint32_t handle;
   uint32_t domain;      /* TVK_DOMAIN_VRAM o _GART */
   uint64_t size;
   uint64_t offset;      /* dirección en el espacio virtual de la GPU (la pone el kernel) */
   uint64_t map_handle;  /* Linux: desplazamiento para mmap() sobre el fd */
   void *map;            /* NULL si no está mapeado */
   uint32_t tile_flags;  /* kind << 8 */
   bool map_read_only;
   bool scattered;
   bool gpu_written;     /* once a command buffer names it for a GPU write; never cleared (atomic) */
   const void *host;     /* imported memory: the owner's pointer. It has no second mapping. */
   uint16_t borrows;     /* submits reading through map right now (driver/tvk_borrow.h, under the device's map_lock) */
   bool borrowed_map;    /* the mapping belongs to those readers, not to the app: the last one removes it */
};

/* Optional private Metal entry point. Only BO-relative offsets cross TVK1. */
int tvk_platform_show(tvk_dev_t dev, uint32_t action, uint32_t surface,
                      uint32_t seed, uint64_t generation, uint32_t handle,
                      uint64_t offset, uint32_t pitch, uint32_t tile_mode,
                      uint32_t host_handle, uint32_t stride);

int tvk_bo_new(tvk_dev_t fd, uint64_t size, uint32_t align, uint32_t domain,
               uint32_t tile_mode, uint32_t tile_flags, struct tvk_bo *bo);
/* Rellena bo a partir de un handle que ya existe (GEM_INFO); no toca map */
int tvk_bo_info(tvk_dev_t fd, uint32_t handle, struct tvk_bo *bo);
int tvk_bo_map(tvk_dev_t fd, struct tvk_bo *bo);
int tvk_bo_map_read(tvk_dev_t fd, struct tvk_bo *bo);
/* dma-buf: es de Linux; otro sistema tiene que fallar aquí hasta tener su forma de compartir */
int tvk_bo_export(tvk_dev_t fd, struct tvk_bo *bo, int *dmabuf);
int tvk_bo_import(tvk_dev_t fd, int dmabuf, struct tvk_bo *bo);
/* macOS only (TVKGPU 1.3.0 with tvkimport=1): wire page aligned memory of this program so the chip can
 * write it. -EACCES where the kernel does not offer it. tvk_bo_free releases it; there is no map. */
int tvk_bo_import_memory(tvk_dev_t fd, const void *address, uint64_t size, struct tvk_bo *bo);
void tvk_bo_unmap(struct tvk_bo *bo);
void tvk_bo_free(tvk_dev_t fd, struct tvk_bo *bo);
/* Espera a que la GPU termine con el BO (para leer o escribir desde la CPU) */
int tvk_bo_wait(tvk_dev_t fd, struct tvk_bo *bo, bool write, bool no_block);

/* Canal de la gráfica (cola de órdenes) con sus objetos de motor: M2MF (copias), 2D y 3D/cálculo */
#define TVK_CTXDMA_VRAM 0xbeef0201   /* ctxdma que crea el kernel con el canal: en nv50 cubre toda la VM */
#define TVK_CTXDMA_GART 0xbeef0202
#define TVK_NOTIFIER    0xbeef0301

struct tvk_channel {
   tvk_dev_t fd;
   uint32_t id;               /* número de canal del kernel */
   uint32_t pushbuf_domains;  /* dónde puede estar el buffer de órdenes */
   uint32_t notifier_offset;
   uint64_t objects[8];       /* identificadores NVIF de los objetos creados (para borrarlos) */
   uint32_t object_count;
};

int tvk_channel_new(tvk_dev_t fd, struct tvk_channel *chan);
void tvk_channel_free(struct tvk_channel *chan);
/* Crea un objeto de motor (clase oclass) con el «handle» que luego se pone en el subcanal */
int tvk_channel_object_new(struct tvk_channel *chan, uint32_t handle, uint32_t oclass);

/* Un envío: trozos de órdenes (cada uno de un BO: el anillo o, p. ej., un buffer de índices que se
 * lee tal cual) y todos los BO que usan las órdenes */
struct tvk_submit_bo {
   struct tvk_bo *bo;
   bool write;
};
struct tvk_push_entry {
   struct tvk_bo *bo;
   uint32_t offset;
   uint32_t bytes;
};
int tvk_channel_submit_checked(struct tvk_channel *chan, const struct tvk_push_entry *push, uint32_t push_count,
                       const struct tvk_submit_bo *bos, uint32_t bo_count, bool *published);
int tvk_channel_submit(struct tvk_channel *chan, const struct tvk_push_entry *push, uint32_t push_count,
                       const struct tvk_submit_bo *bos, uint32_t bo_count);

/* Cabeceras de paquete del FIFO (subcanal, método, número de palabras) */
static inline uint32_t
tvk_pkhdr(unsigned subc, unsigned mthd, unsigned size)
{
   return (size << 18) | (subc << 13) | mthd;
}

/* Igual, pero sin avanzar el método (todas las palabras al mismo) */
static inline uint32_t
tvk_pkhdr_ni(unsigned subc, unsigned mthd, unsigned size)
{
   return 0x40000000 | (size << 18) | (subc << 13) | mthd;
}

#endif
