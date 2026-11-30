# Package-native integration for the host half of Porta. No service is enabled.
if(SUNSHINE_BUILD_APPIMAGE OR SUNSHINE_BUILD_FLATPAK OR SUNSHINE_BUILD_HOMEBREW)
    message(FATAL_ERROR "Porta system-host integration requires a native Linux package")
endif()

set(PORTA_LIBEXEC_DIR "${CMAKE_INSTALL_FULL_LIBEXECDIR}/porta")
set(PORTA_HOST_BINARY "${CMAKE_INSTALL_FULL_BINDIR}/porta-host")
set(PORTA_SYSTEM_UNIT_DIR "lib/systemd/system" CACHE PATH "Porta system unit directory")
set(PORTA_SOURCE_DIR "${SUNSHINE_SOURCE_ASSETS_DIR}/linux/porta")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/porta")

foreach(file porta-host-launch porta-hostctl porta-host-admin porta-host-runtime porta_paths.py
             porta-host@.service org.porta.host.policy postinst)
    configure_file("${PORTA_SOURCE_DIR}/${file}.in" "${CMAKE_CURRENT_BINARY_DIR}/porta/${file}" @ONLY)
endforeach()
install(PROGRAMS "${CMAKE_CURRENT_BINARY_DIR}/porta/porta-host-launch"
                 "${CMAKE_CURRENT_BINARY_DIR}/porta/porta-host-admin"
                 "${CMAKE_CURRENT_BINARY_DIR}/porta/porta-host-runtime"
        DESTINATION "${CMAKE_INSTALL_LIBEXECDIR}/porta")
install(PROGRAMS "${CMAKE_CURRENT_BINARY_DIR}/porta/porta-hostctl" DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES "${PORTA_SOURCE_DIR}/porta_host.py" "${PORTA_SOURCE_DIR}/porta_hostctl.py"
              "${PORTA_SOURCE_DIR}/porta_camera.py"
              "${CMAKE_CURRENT_BINARY_DIR}/porta/porta_paths.py"
        DESTINATION "${CMAKE_INSTALL_LIBEXECDIR}/porta")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/porta/porta-host@.service" DESTINATION "${PORTA_SYSTEM_UNIT_DIR}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/porta/org.porta.host.policy"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/polkit-1/actions")
install(FILES "${PORTA_SOURCE_DIR}/90-porta-host.preset" DESTINATION "lib/systemd/system-preset")
install(FILES "${SUNSHINE_SOURCE_ASSETS_DIR}/linux/misc/60-sunshine.rules"
        DESTINATION "lib/udev/rules.d" RENAME "60-porta-host.rules")
install(FILES "${SUNSHINE_SOURCE_ASSETS_DIR}/linux/misc/60-sunshine.conf"
        DESTINATION "lib/modules-load.d" RENAME "porta-host.conf")
install(PROGRAMS "${CMAKE_CURRENT_BINARY_DIR}/porta/postinst" DESTINATION "${CMAKE_INSTALL_DATADIR}/porta/host/packaging")
