# Links with an installed libvcol ("make install" in vcol/); PKG_CONFIG_PATH says where, if it is not in a usual place.
{
  "targets": [
    {
      "target_name": "vcol",
      "sources": ["jsport.c", "tsport.c"],
      "defines": ["NAPI_VERSION=8"],
      "cflags_c": ["-std=gnu11", "<!@(pkg-config --cflags vcol)"],
      "libraries": ["<!@(pkg-config --libs vcol)"],
      "xcode_settings": {
        "GCC_C_LANGUAGE_STANDARD": "gnu11",
        "OTHER_CFLAGS": ["<!@(pkg-config --cflags vcol)"]
      }
    }
  ]
}
