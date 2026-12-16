project('porter', 'c',
  version: '0.1.0',
  license: 'GPL-3.0-or-later',
  meson_version: '>= 1.0',
  default_options: ['c_std=gnu11', 'warning_level=2', 'buildtype=debugoptimized'],
)

add_project_arguments('-Wno-unused-parameter', '-DG_LOG_DOMAIN="porter"', language: 'c')

gnome = import('gnome')
cc = meson.get_compiler('c')

pam_dep = cc.find_library('pam')
# Linux-PAM 1.4+; only the hidden --pam-confdir test option needs it.
if cc.has_function('pam_start_confdir', dependencies: pam_dep,
                   prefix: '#include <security/pam_appl.h>')
  add_project_arguments('-DHAVE_PAM_START_CONFDIR', language: 'c')
endif

deps = [
  # Must precede libwayland (pulled in by gtk4) in link order.
  dependency('gtk4-layer-shell-0', version: '>= 1.2'),
  dependency('gtk4', version: '>= 4.12'),
  dependency('gio-unix-2.0', version: '>= 2.76'),
  dependency('json-glib-1.0', version: '>= 1.6'),
  pam_dep,
]

resources = gnome.compile_resources('porter-resources',
  'data/porter.gresource.xml',
  source_dir: 'data',
  c_name: 'porter',
)

executable('porter',
  'src/main.c',
  'src/auth.c',
  'src/config.c',
  'src/form.c',
  'src/greet.c',
  'src/greetd.c',
  'src/lock.c',
  'src/log.c',
  'src/power.c',
  'src/sessions.c',
  'src/stage.c',
  'src/theme.c',
  resources,
  dependencies: deps,
  install: true,
)

# Test helper: a fake greetd socket for scripts/greet-tests.sh.
executable('mock-greetd',
  'tests/mock-greetd.c',
  dependencies: [dependency('glib-2.0'), dependency('json-glib-1.0')],
  install: false,
)

# Unit tests for the GLib-only modules: meson test -C build
test('units', executable('unit-tests',
  'tests/unit-tests.c',
  'src/config.c',
  'src/sessions.c',
  dependencies: [dependency('glib-2.0')],
  install: false,
))
