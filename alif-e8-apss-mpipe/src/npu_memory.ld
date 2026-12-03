/* This bank is mapped as shared, non-cacheable normal memory by the Alif SoC. */
SECTION_DATA_PROLOGUE(.npu_arena, (NOLOAD),)
{
    . = ALIGN(64);
    KEEP(*(.npu_arena))
    KEEP(*(.npu_arena.*))
} GROUP_LINK_IN(SRAM1)

/* DMA buffers must use non-cacheable, globally addressable SRAM1. */
SECTION_DATA_PROLOGUE(.alif_media, (NOLOAD),)
{
    . = ALIGN(64);
    KEEP(*(.alif_media))
    KEEP(*(.alif_media.*))
} GROUP_LINK_IN(SRAM1)

#ifdef CONFIG_FACE_DMA_CROP
/* DMA1 uses the HP global alias to write this CPU-local scratch buffer. */
SECTION_DATA_PROLOGUE(.face_dtcm, (NOLOAD),)
{
    . = ALIGN(64);
    KEEP(*(.face_dtcm))
} GROUP_LINK_IN(DTCM)
#endif
