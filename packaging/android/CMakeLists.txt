#
#    Copyright 2019-2020 Kai Pastor
#    
#    This file is part of OpenOrienteering.
# 
#    OpenOrienteering is free software: you can redistribute it and/or modify
#    it under the terms of the GNU General Public License as published by
#    the Free Software Foundation, either version 3 of the License, or
#    (at your option) any later version.
# 
#    OpenOrienteering is distributed in the hope that it will be useful,
#    but WITHOUT ANY WARRANTY; without even the implied warranty of
#    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
#    GNU General Public License for more details.
# 
#    You should have received a copy of the GNU General Public License
#    along with OpenOrienteering.  If not, see <http://www.gnu.org/licenses/>.

# Convenient access to files controlling APK packaging
add_custom_target(APK SOURCES
  AndroidManifest.xml.in
  CPackConfig.cmake.in
  strings.xml.in
)

if(NOT ANDROID)
	return()
endif()

add_custom_target(apk_install_target
  COMMAND "${CMAKE_COMMAND}"
    "-DCMAKE_INSTALL_PREFIX=${ANDROID_PACKAGE_SOURCE_DIR}"
    "-DCMAKE_INSTALL_DO_STRIP=1"
    -P cmake_install.cmake
  WORKING_DIRECTORY "${PROJECT_BINARY_DIR}"
  VERBATIM
)
add_dependencies(apk_install_target Mapper Mapper_Android Mapper_translations Mapper-manual-HTML)
add_dependencies(apk apk_install_target)
add_dependencies(aab apk_install_target)

configure_file(
  "CPackConfig.cmake.in"
  "${PROJECT_BINARY_DIR}/CPackConfig.cmake"
  @ONLY
)

# Setup ANDROID_PACKAGE_SOURCE_DIR for cmake/androiddeployqt

configure_file(
  "AndroidManifest.xml.in"
  "${ANDROID_PACKAGE_SOURCE_DIR}/AndroidManifest.xml"
  @ONLY
)

configure_file(
  "strings.xml.in"
  "${ANDROID_PACKAGE_SOURCE_DIR}/res/values/strings.xml"
  @ONLY
)

set(icons
  drawable-ldpi   36
  drawable-mdpi   48
  drawable-hdpi   72
  drawable-xhdpi  96
)
while(icons)
	list(GET icons 0 drawable)
	list(GET icons 1 size)
	file(INSTALL
	  DESTINATION "${ANDROID_PACKAGE_SOURCE_DIR}/res/${drawable}"
	  TYPE FILE
	  FILES "${PROJECT_SOURCE_DIR}/images/mapper-icon/Mapper-${size}.png"
	  RENAME "icon.png"
	)
	list(REMOVE_AT icons 0 1)
endwhile()

get_target_property(INPUT_SOURCE_DIR Mapper_Android SOURCE_DIR)
get_target_property(INPUT_FILES Mapper_Android SOURCES)
foreach(file IN LISTS INPUT_FILES)
	if("${file}" MATCHES "java/(org/openorienteering/mapper/.*.java)")
		configure_file(
		  "${INPUT_SOURCE_DIR}/${file}"
		  "${ANDROID_PACKAGE_SOURCE_DIR}/src/${CMAKE_MATCH_1}"
		  @ONLY
		)
	endif()
endforeach()
