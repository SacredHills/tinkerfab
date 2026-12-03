# The Linux installer: `cpack` after building makes a .deb for the distribution
# it was built on. Libraries are not copied in; the package depends on the
# distribution's own.
install(FILES packaging/linux/tinkerfab.desktop DESTINATION share/applications)
install(FILES packaging/icon/tinkerfab.png DESTINATION share/icons/hicolor/256x256/apps)
install(FILES packaging/THIRD_PARTY_NOTICES.txt packaging/licenses/NanoSVG-LICENSE.txt
  DESTINATION share/doc/tinkerfab)

set(CPACK_GENERATOR DEB)
set(CPACK_PACKAGE_NAME tinkerfab)
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Simple 3D CAD with sculpting")
set(CPACK_PACKAGE_CONTACT "TinkerFab <SacredHills@users.noreply.github.com>")
set(CPACK_PACKAGING_INSTALL_PREFIX /usr)
set(CPACK_STRIP_FILES ON)
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SECTION graphics)
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON) # works out the libraries to depend on
include(CPack)
