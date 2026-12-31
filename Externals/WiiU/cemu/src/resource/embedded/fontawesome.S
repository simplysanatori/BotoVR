#ifdef _WIN32
.section .rdata,"dr"
#else
.section .rodata,"",%progbits
#endif
.global g_fontawesome_data, g_fontawesome_size

g_fontawesome_data:
.incbin "fontawesome-webfont.ttf"
g_fontawesome_size:
.int g_fontawesome_size - g_fontawesome_data

#ifndef _WIN32
.section .note.GNU-stack,"",%progbits
#endif
