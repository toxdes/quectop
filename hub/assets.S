#ifdef __APPLE__
.section __TEXT,__const
#define asset_style _asset_style
#define asset_style_end _asset_style_end
#define asset_app _asset_app
#define asset_app_end _asset_app_end
#define asset_index _asset_index
#define asset_index_end _asset_index_end
#elif defined(_WIN32)
.section .rdata,"dr"
#else
.section .rodata
#endif
.global asset_style, asset_style_end, asset_app, asset_app_end
.global asset_index, asset_index_end
asset_style:
.incbin ".build/style.css"
asset_style_end:
asset_app:
.incbin ".build/app.js"
asset_app_end:
asset_index:
.incbin ".build/index.html"
asset_index_end:
#ifdef __linux__
.section .note.GNU-stack,"",%progbits
#endif
