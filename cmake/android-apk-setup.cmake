# Android setup which must run before find_package(Qt..) (as of 5.15)

set(ANDROID_VERSION_CODE "${Mapper_VERSION_CODE}")
set(ANDROID_VERSION_NAME "${Mapper_VERSION_DISPLAY}")

set(MAPPER_APP_ID "default" CACHE STRING
    "Mapper Android App ID, either an explicit ID, or 'default'"
)
mark_as_advanced(MAPPER_APP_ID)
if(MAPPER_APP_ID STREQUAL "default" OR NOT MAPPER_APP_ID)
    # 'default' means 'org.openorienteering.mapper' plus suffix on custom version.
    # Hiding the cached setting by transient variable.
    if("${Mapper_VERSION_DISPLAY}" STREQUAL "${Mapper_VERSION}")
        set(MAPPER_APP_ID "org.openorienteering.mapper")
    else()
        set(MAPPER_APP_ID "org.openorienteering.mapper.developer")
    endif()
endif()

# The folder where to stage the APK sources for the actual app ID.
set(ANDROID_PACKAGE_SOURCE_DIR "${PROJECT_BINARY_DIR}/packaging/android/${MAPPER_APP_ID}")

# Handled by Qt 5.15
#set(ANDROID_MIN_SDK_VERSION "21" CACHE STRING "The minimum version of the OS to be compatible with")
#set(ANDROID_TARGET_SDK_VERSION "28" CACHE STRING "Maximum API level which can be used")
