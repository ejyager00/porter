;; Development environment for porter: guix shell -m manifest.scm
(specifications->manifest
 '(;; build
   "gcc-toolchain" "meson" "ninja" "pkg-config"
   ;; xz: libtiff-4.pc (via gtk) Requires liblzma, which Guix does not propagate
   "xz"
   "glib" "glib:bin" "gtk" "gtk4-layer-shell" "json-glib" "linux-pam"
   ;; test harness: headless sway, screenshots, synthetic input
   "sway" "grim" "wtype"))
