# Klest tests (ADR 0006).
#
# Unit and headless compositor integration tests. Each test is a small
# executable that returns non-zero on failure; `meson test` runs them all.

test_version = executable(
    'test-version',
    'test_version.c',
    dependencies: klest_core_dep,
)
test('version', test_version)

test_config = executable(
    'test-config',
    'test_config.c',
    dependencies: klest_config_dep,
)
test('config', test_config)

if have_compositor and wayland_client_dep.found()
    test_bindings = executable(
        'test-bindings',
        'test_bindings.c',
        '../src/compositor/bindings.c',
        include_directories: include_directories('../src'),
        dependencies: [xkbcommon_dep, klest_config_dep],
    )
    test('bindings', test_bindings)

    test_window_placement = executable(
        'test-window-placement',
        'test_window_placement.c',
        '../src/compositor/placement.c',
        include_directories: include_directories('../src'),
        dependencies: wlroots_dep,
    )
    test('window-placement', test_window_placement)

    test_panel_layout = executable(
        'test-panel-layout',
        'test_panel_layout.c',
        '../src/components/klest-panel-layout.c',
        include_directories: include_directories('../src'),
    )
    test('panel-layout', test_panel_layout)

    test_launcher_filter = executable(
        'test-launcher-filter',
        'test_launcher_filter.c',
        '../src/components/klest-launcher-filter.c',
        include_directories: include_directories('../src'),
        dependencies: xkbcommon_dep,
    )
    test('launcher-filter', test_launcher_filter)

    test_wallpaper = executable(
        'test-wallpaper',
        'test_wallpaper.c',
        '../src/components/wallpaper.c',
        include_directories: include_directories('../src'),
        dependencies: [stb_image_dep, m_dep],
    )
    test('wallpaper', test_wallpaper)

    xdg_shell_xml = wayland_protocols_dep.get_variable('pkgdatadir') / 'stable/xdg-shell/xdg-shell.xml'
    xdg_shell_client_header = custom_target(
        'xdg-shell-client-protocol.h',
        input: xdg_shell_xml,
        output: 'xdg-shell-client-protocol.h',
        command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
    )
    xdg_shell_client_code = custom_target(
        'xdg-shell-client-protocol.c',
        input: xdg_shell_xml,
        output: 'xdg-shell-client-protocol.c',
        command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
    )
    workspace_client_header = custom_target(
        'klest-workspace-v1-client-protocol.h',
        input: klest_workspace_xml,
        output: 'klest-workspace-v1-client-protocol.h',
        command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
    )
    workspace_client_code = custom_target(
        'klest-workspace-v1-client-protocol.c',
        input: klest_workspace_xml,
        output: 'klest-workspace-v1-client-protocol.c',
        command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
    )
    screencopy_xml = files('../protocol/wlr-screencopy-unstable-v1.xml')
    screencopy_client_header = custom_target(
        'wlr-screencopy-unstable-v1-client-protocol.h',
        input: screencopy_xml,
        output: 'wlr-screencopy-unstable-v1-client-protocol.h',
        command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
    )
    screencopy_client_code = custom_target(
        'wlr-screencopy-unstable-v1-protocol.c',
        input: screencopy_xml,
        output: 'wlr-screencopy-unstable-v1-protocol.c',
        command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
    )
    xwayland_vkbd_xml = files('../protocol/virtual-keyboard-unstable-v1.xml')
    xwayland_vkbd_header = custom_target(
        'xwayland-test-virtual-keyboard-client-protocol.h',
        input: xwayland_vkbd_xml,
        output: 'xwayland-test-virtual-keyboard-client-protocol.h',
        command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
    )
    xwayland_vkbd_code = custom_target(
        'xwayland-test-virtual-keyboard-protocol.c',
        input: xwayland_vkbd_xml,
        output: 'xwayland-test-virtual-keyboard-protocol.c',
        command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
    )
    virtual_pointer_xml = files('../protocol/wlr-virtual-pointer-unstable-v1.xml')
    virtual_pointer_header = custom_target(
        'wlr-virtual-pointer-unstable-v1-client-protocol.h',
        input: virtual_pointer_xml,
        output: 'wlr-virtual-pointer-unstable-v1-client-protocol.h',
        command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
    )
    virtual_pointer_code = custom_target(
        'wlr-virtual-pointer-unstable-v1-protocol.c',
        input: virtual_pointer_xml,
        output: 'wlr-virtual-pointer-unstable-v1-protocol.c',
        command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
    )

    test_compositor_client = executable(
        'test-compositor-client',
        'test_compositor_client.c',
        '../src/wayland/shm.c',
        xdg_shell_client_header,
        xdg_shell_client_code,
        workspace_client_header,
        workspace_client_code,
        screencopy_client_header,
        screencopy_client_code,
        xwayland_vkbd_header,
        xwayland_vkbd_code,
        virtual_pointer_header,
        virtual_pointer_code,
        include_directories: include_directories('../src'),
        dependencies: [wayland_client_dep, xkbcommon_dep],
    )
    test_compositor = executable('test-compositor', 'test_compositor.c')
    compositor_integration_args = [
        meson.project_build_root() / 'src/klest',
        test_compositor_client.full_path(),
        meson.current_build_dir(),
    ]
    # Headless integration tests each run a full compositor — and therefore an
    # XWayland on system-wide X displays under /tmp. Run them sequentially so
    # one compositor's XWayland cannot die while the next test's XWM starts.
    compositor_integration_env = ['KLEST_TEST_CLIENT_TIMEOUT_MS=25000']
    test('compositor-integration', test_compositor,
        args: compositor_integration_args,
        env: compositor_integration_env,
        timeout: 45,
        is_parallel: false)
    if xcb_dep.found() and xwayland_program.found()
        test_x11_client = executable(
            'test-x11-client',
            'test_x11_client.c',
            dependencies: xcb_dep,
        )
        xwayland_integration_env = compositor_integration_env + [
            'KLEST_TEST_XWAYLAND=1',
        ]
        test('xwayland-integration', test_compositor, args: [
            meson.project_build_root() / 'src/klest',
            test_compositor_client.full_path(),
            meson.current_build_dir(),
            test_x11_client.full_path(),
        ], env: xwayland_integration_env, timeout: 45, is_parallel: false)
    endif

    test_autostart = executable('test-autostart', 'test_autostart.c')
    test('autostart-integration', test_autostart, args: [
        meson.project_build_root() / 'src/klest',
        meson.current_build_dir(),
    ], timeout: 30, is_parallel: false)

    virtual_keyboard_xml = files('../protocol/virtual-keyboard-unstable-v1.xml')
    virtual_keyboard_header = custom_target(
        'virtual-keyboard-unstable-v1-client-protocol.h',
        input: virtual_keyboard_xml,
        output: 'virtual-keyboard-unstable-v1-client-protocol.h',
        command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
    )
    virtual_keyboard_code = custom_target(
        'virtual-keyboard-unstable-v1-protocol.c',
        input: virtual_keyboard_xml,
        output: 'virtual-keyboard-unstable-v1-protocol.c',
        command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
    )

    test_virtual_input = executable(
        'test-virtual-input',
        'test_virtual_input.c',
        '../src/wayland/shm.c',
        xdg_shell_client_header,
        xdg_shell_client_code,
        workspace_client_header,
        workspace_client_code,
        virtual_keyboard_header,
        virtual_keyboard_code,
        virtual_pointer_header,
        virtual_pointer_code,
        include_directories: include_directories('../src'),
        dependencies: [wayland_client_dep, xkbcommon_dep],
    )
    test('virtual-input-integration', test_virtual_input, args: [
        meson.project_build_root() / 'src/klest',
        meson.current_build_dir(),
    ], env: [
        'KLEST_PANEL_TEST_EXECUTABLE=' +
            (meson.project_build_root() / 'src/klest-panel'),
        'KLEST_LAUNCHER_TEST_EXECUTABLE=' +
            (meson.project_build_root() / 'src/klest-launcher'),
        'KLEST_BACKGROUND_TEST_EXECUTABLE=' +
            (meson.project_build_root() / 'src/klest-background'),
    ], timeout: 60, is_parallel: false)


    # Command-line contract and no-compositor behaviour of the components.
    component_cli_args = [
        meson.project_build_root() / 'src/klest',
        meson.project_build_root() / 'src/klest-panel',
        meson.project_build_root() / 'src/klest-launcher',
        meson.project_build_root() / 'src/klest-background',
    ]
    if have_notify
        component_cli_args += meson.project_build_root() / 'src/klest-notify'
    endif
    test_component_cli = executable('test-component-cli', 'test_component_cli.c')
    test('component-cli', test_component_cli, args: component_cli_args,
        timeout: 30, is_parallel: false)

    test('background-integration', test_compositor, args: [
        meson.project_build_root() / 'src/klest',
        meson.project_build_root() / 'src/klest-background',
        meson.current_build_dir(),
        '--once',
    ], timeout: 30, is_parallel: false)

    # Same run, but with a PNG wallpaper configured: exercises the decode +
    # cover-scale + buffer upload path end to end inside the real component.
    wallpaper_config = configure_file(
        input: 'fixtures/wallpaper-config.toml.in',
        output: 'wallpaper-config.toml',
        configuration: {
            'WALLPAPER': meson.current_source_dir() / 'fixtures/wallpaper.png',
        },
    )
    test('background-wallpaper-integration', test_compositor, args: [
        meson.project_build_root() / 'src/klest',
        meson.project_build_root() / 'src/klest-background',
        meson.current_build_dir(),
        '--once',
    ], env: [
        'KLEST_CONFIG=' + (meson.current_build_dir() / 'wallpaper-config.toml'),
    ], timeout: 30, is_parallel: false)

    test('panel-integration', test_compositor, args: [
        meson.project_build_root() / 'src/klest',
        meson.project_build_root() / 'src/klest-panel',
        meson.current_build_dir(),
        '--once',
    ], timeout: 30, is_parallel: false)

    test('launcher-integration', test_compositor, args: [
        meson.project_build_root() / 'src/klest',
        meson.project_build_root() / 'src/klest-launcher',
        meson.current_build_dir(),
        '--once',
    ], timeout: 30, is_parallel: false)

    if have_notify
        test('notify-integration', test_compositor, args: [
            meson.project_build_root() / 'src/klest',
            meson.project_build_root() / 'src/klest-notify',
            meson.current_build_dir(),
            '--once',
        ], timeout: 30, is_parallel: false)

        dbus_run_session = find_program('dbus-run-session')
        test_notify_dbus = executable(
            'test-notify-dbus',
            'test_notify_dbus.c',
            dependencies: sdbus_dep,
        )
        test('notify-dbus-integration', dbus_run_session, args: [
            '--',
            test_compositor.full_path(),
            meson.project_build_root() / 'src/klest',
            test_notify_dbus.full_path(),
            meson.current_build_dir(),
        ], env: [
            'KLEST_NOTIFY_TEST_EXECUTABLE=' +
                (meson.project_build_root() / 'src/klest-notify'),
        ], timeout: 30, is_parallel: false)
    endif
endif
