#!/usr/bin/env python3
"""SotC-Android: a real second queue in Turnip's graphics family (KGSL).

The game waits for copies of data the GPU already wrote, and those copies sit in the one graphics
queue behind the rest of the frame. With a second queue backed by its own KGSL context (not the
emulated alias, which shares the first queue's context) and a higher KGSL priority, the emulator
can submit those copies apart and the kernel can preempt the frame to run them.

- tu_device.cc: the graphics families advertise 2 queues.
- tu_knl_kgsl.cc: kgsl_context_create takes extra flags; the queue at index 1 of a family gets
  KGSL priority TU_SOTC_Q1_PRIO (default 1; lower = higher priority, 0 = the kernel's default).

Run from the Mesa root. Every edit anchors on exact text and fails if Mesa changed there; running
it again changes nothing.
"""
import pathlib
import sys

ROOT = pathlib.Path(".")


def edit(path, old, new, done_marker):
    p = ROOT / path
    s = p.read_text()
    if done_marker in s:
        print(f"{path}: already applied")
        return
    if s.count(old) != 1:
        sys.exit(f"{path}: anchor not found exactly once:\n{old}")
    p.write_text(s.replace(old, new))
    print(f"{path}: applied")


# 1. Two queues in the graphics families.
dev = "src/freedreno/vulkan/tu_device.cc"
s = (ROOT / dev).read_text()
if "/* sotc: 2 queues */" not in s:
    old_gfx = (
        "static const VkQueueFamilyProperties tu_gfx_queue_family_properties = {\n"
        "   .queueFlags =\n"
        "      VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT,\n"
        "   .queueCount = 1,\n"
    )
    old_sparse = (
        "      VK_QUEUE_SPARSE_BINDING_BIT,\n"
        "   .queueCount = 1,\n"
        "   .timestampValidBits = 48,\n"
        "   .minImageTransferGranularity = { 1, 1, 1 },\n"
        "};\n\n"
        "static const VkQueueFamilyProperties tu_sparse_queue_family_properties"
    )
    for old in (old_gfx, old_sparse):
        if s.count(old) != 1:
            sys.exit(f"{dev}: anchor not found exactly once:\n{old}")
    s = s.replace(old_gfx, old_gfx.replace(".queueCount = 1,", ".queueCount = 2, /* sotc: 2 queues */"))
    s = s.replace(old_sparse, old_sparse.replace(".queueCount = 1,", ".queueCount = 2, /* sotc: 2 queues */"))
    (ROOT / dev).write_text(s)
    print(f"{dev}: applied")
else:
    print(f"{dev}: already applied")

# 2. KGSL context per queue, with a higher priority for queue index 1.
kgsl = "src/freedreno/vulkan/tu_knl_kgsl.cc"
edit(
    kgsl,
    "kgsl_context_create(struct tu_device *dev, uint32_t *context_id)\n"
    "{\n"
    "   struct kgsl_drawctxt_create req = {\n"
    "      .flags = KGSL_CONTEXT_SAVE_GMEM |\n"
    "              KGSL_CONTEXT_NO_GMEM_ALLOC |\n"
    "              KGSL_CONTEXT_PREAMBLE,\n"
    "   };\n",
    "kgsl_context_create(struct tu_device *dev, uint32_t *context_id,\n"
    "                    uint32_t extra_flags = 0 /* sotc: second queue priority */)\n"
    "{\n"
    "   struct kgsl_drawctxt_create req = {\n"
    "      .flags = KGSL_CONTEXT_SAVE_GMEM |\n"
    "              KGSL_CONTEXT_NO_GMEM_ALLOC |\n"
    "              KGSL_CONTEXT_PREAMBLE | extra_flags,\n"
    "   };\n",
    "sotc: second queue priority",
)
edit(
    kgsl,
    "kgsl_submitqueue_new(struct tu_device *dev, struct tu_queue *queue)\n"
    "{\n"
    "   int ret = kgsl_context_create(dev, &queue->msm_queue_id);\n",
    "kgsl_submitqueue_new(struct tu_device *dev, struct tu_queue *queue)\n"
    "{\n"
    "   /* sotc: the second queue of a family gets a higher KGSL priority (lower value). */\n"
    "   uint32_t extra = 0;\n"
    "   if (queue->vk.index_in_family == 1) {\n"
    "      const char *v = getenv(\"TU_SOTC_Q1_PRIO\");\n"
    "      const unsigned prio = v ? (unsigned)atoi(v) : 1u;\n"
    "      extra = (prio << KGSL_CONTEXT_PRIORITY_SHIFT) & KGSL_CONTEXT_PRIORITY_MASK;\n"
    "   }\n"
    "   int ret = kgsl_context_create(dev, &queue->msm_queue_id, extra);\n",
    "sotc: the second queue of a family",
)
