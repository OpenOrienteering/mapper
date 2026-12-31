# Transition

if("${CMAKE_CXX_CLANG_TIDY},${CMAKE_CXX_INCLUDE_WHAT_YOU_USE}" MATCHES "/code-check-wrapper.sh")
    message(WARNING [[
code-check-wrapper.sh is obsolete.
Reconfigure the follwing CMake cache variables:

  CMAKE_CXX_CLANG_TIDY
  CMAKE_CXX_INCLUDE_WHAT_YOU_USE

These variable can take arguments separated by ';'.
You can apply our iwyu customizations with e.g.:

 "-DCMAKE_CXX_INCLUDE_WHAT_YOU_USE/usr/bin/iwyu;-Xiwyu;--mapping_file=<SOURCE_DIR>/iwyu-mapper.imp;-Xiwyu;--check_also=*_p.h"
]])
endif()

# Set SKIP_LINTING for files which have not been sufficiently modernized.
# Do not add newly added files.

set_source_files_properties(
    src/core/autosave.cpp
    src/core/app_permissions.cpp
    src/core/app_permissions_android.cpp
    src/core/latlon.cpp
    src/core/map_color.cpp
    src/core/map_grid.cpp
    src/core/map_part.cpp
    src/core/map_view.cpp
    src/core/path_coord.cpp
    src/core/storage_location.cpp
    src/core/symbols/area_symbol.cpp
    src/core/symbols/line_text_symbol.cpp
    src/core/symbols/text_symbol.cpp
    src/core/virtual_coord_vector.cpp
    src/core/virtual_path.cpp
    src/fileformats/file_format_registry.cpp
    src/global.cpp
    src/gui/about_dialog.cpp
    src/gui/autosave_dialog.cpp
    src/gui/color_dialog.cpp
    src/gui/home_screen_controller.cpp
    src/gui/main_window.cpp
    src/gui/main_window_controller.cpp
    src/gui/map/map_dialog_scale.cpp
    src/gui/map/map_editor_activity.cpp
    src/gui/map/new_map_dialog.cpp
    src/gui/modifier_key.cpp
    src/gui/print_progress_dialog.cpp
    src/gui/print_tool.cpp
    src/gui/symbols/icon_properties_widget.cpp
    src/gui/symbols/symbol_properties_widget.cpp
    src/gui/symbols/symbol_setting_dialog.cpp
    src/gui/task_dialog.cpp
    src/gui/touch_cursor.cpp
    src/gui/widgets/color_dropdown.cpp
    src/gui/widgets/color_list_widget.cpp
    src/gui/widgets/compass_display.cpp
    src/gui/widgets/home_screen_widget.cpp
    src/gui/widgets/pie_menu.cpp
    src/gui/widgets/segmented_button_layout.cpp
    src/gui/widgets/symbol_dropdown.cpp
    src/gui/widgets/symbol_render_widget.cpp
    src/gui/widgets/symbol_widget.cpp
    src/gui/widgets/tags_widget.cpp
    src/gui/widgets/text_browser.cpp
    src/mapper_resource.cpp
    src/templates/template_adjust.cpp
    src/templates/template_dialog_reopen.cpp
    src/templates/template_loader.cpp
    src/templates/template_position_dock_widget.cpp
    src/templates/template_positioning_dialog.cpp
    src/tools/box_zoom_tool.cpp
    src/tools/cut_hole_tool.cpp
    src/tools/cut_tool.cpp
    src/tools/cutout_operation.cpp
    src/tools/cutout_tool.cpp
    src/tools/distribute_points_tool.cpp
    src/tools/draw_circle_tool.cpp
    src/tools/draw_freehand_tool.cpp
    src/tools/draw_line_and_area_tool.cpp
    src/tools/draw_path_tool.cpp
    src/tools/draw_point_gps_tool.cpp
    src/tools/draw_point_tool.cpp
    src/tools/draw_rectangle_tool.cpp
    src/tools/draw_text_tool.cpp
    src/tools/edit_line_tool.cpp
    src/tools/edit_point_tool.cpp
    src/tools/edit_tool.cpp
    src/tools/fill_tool.cpp
    src/tools/object_selector.cpp
    src/tools/pan_tool.cpp
    src/tools/point_handles.cpp
    src/tools/rotate_pattern_tool.cpp
    src/tools/rotate_tool.cpp
    src/tools/scale_tool.cpp
    src/tools/tool.cpp
    src/tools/tool_base.cpp
    src/tools/tool_helpers.cpp
    src/undo/map_part_undo.cpp
    src/undo/object_undo.cpp
    src/undo/undo.cpp
    src/util/encoding.cpp
    src/util/item_delegates.cpp
    src/util/mapper_service_proxy.cpp
    src/util/matrix.cpp
    src/util/recording_translator.cpp
    src/util/scoped_signals_blocker.cpp
    src/util/transformation.cpp
    src/util/translation_util.cpp
    DIRECTORY src
    PROPERTIES SKIP_LINTING 1
)

set_source_files_properties(
    src/sensors/compass.cpp
    src/sensors/fake_position_plugin.cpp
    src/sensors/fake_position_source.cpp
    src/sensors/gps_display.cpp
    src/sensors/gps_temporary_markers.cpp
    src/sensors/gps_track_recorder.cpp
    src/sensors/nmea_position_plugin.cpp
    src/sensors/powershell_position_plugin.cpp
    src/sensors/powershell_position_source.cpp
    DIRECTORY src/sensors
    PROPERTIES SKIP_LINTING 1
)

if(Mapper_USE_GDAL)
    set_source_files_properties(
        src/gdal/gdal_file.cpp
        src/gdal/gdal_image_reader.cpp
        src/gdal/gdal_manager.cpp
        src/gdal/gdal_template.cpp
        src/gdal/kmz_groundoverlay_export.cpp
        src/gdal/mapper_gdal_info.cpp
        src/gdal/ogr_file_format.cpp
        src/gdal/ogr_template.cpp
        DIRECTORY src/gdal
        PROPERTIES SKIP_LINTING 1
    )
endif()

if(Mapper_WITH_COVE)
    set_source_files_properties(
        3rd-party/cove/app/ImageView.cpp
        3rd-party/cove/app/PolygonsView.cpp
        3rd-party/cove/app/Settings.cpp
        3rd-party/cove/app/UIProgressDialog.cpp
        3rd-party/cove/app/classificationconfigform.cpp
        3rd-party/cove/app/colorseditform.cpp
        3rd-party/cove/app/coverunner.cpp
        3rd-party/cove/app/mainform.cpp
        3rd-party/cove/app/vectorizationconfigform.cpp
        3rd-party/cove/libvectorizer/AlphaGetter.cpp
        3rd-party/cove/libvectorizer/Concurrency.cpp
        3rd-party/cove/libvectorizer/FIRFilter.cpp
        3rd-party/cove/libvectorizer/KohonenMap.cpp
        3rd-party/cove/libvectorizer/MapColor.cpp
        3rd-party/cove/libvectorizer/Morphology.cpp
        3rd-party/cove/libvectorizer/ParallelImageProcessing.cpp
        3rd-party/cove/libvectorizer/PatternGetter.cpp
        3rd-party/cove/libvectorizer/Polygons.cpp
        3rd-party/cove/libvectorizer/Vectorizer.cpp
        DIRECTORY 3rd-party/cove
        PROPERTIES SKIP_LINTING ON
    )
    
    set_source_files_properties(
        3rd-party/cove/tests/ParallelImageProcessingTest.cpp
        3rd-party/cove/tests/PolygonTest.cpp
        DIRECTORY 3rd-party/cove/tests
        PROPERTIES SKIP_LINTING ON
    )
endif()

if(NOT ANDROID)
    set_source_files_properties(
        3rd-party/qtsingleapplication/src/qtlocalpeer.cpp
        3rd-party/qtsingleapplication/src/qtlockedfile.cpp
        3rd-party/qtsingleapplication/src/qtlockedfile_unix.cpp
        3rd-party/qtsingleapplication/src/qtlockedfile_win.cpp
        3rd-party/qtsingleapplication/src/qtsingleapplication.cpp
        3rd-party/qtsingleapplication/src/qtsinglecoreapplication.cpp
        DIRECTORY 3rd-party/qtsingleapplication
        PROPERTIES SKIP_LINTING 1
    )
    
    set_source_files_properties(
        src/printsupport/advanced_pdf_printer.cpp
        src/printsupport/printer_properties.cpp
        src/printsupport/printer_properties_win.cpp
        src/printsupport/qt-5.12.4/advanced_pdf.cpp
        src/printsupport/qt-5.12.4/printengine_advanced_pdf.cpp
        src/printsupport/qt-5.12.4/qfontsubset.cpp
        src/printsupport/qt-5.12.4/qfontsubset_agl.cpp
        DIRECTORY src/printsupport
        PROPERTIES SKIP_LINTING 1
    )
endif()    

if(NOT CMAKE_CROSSCOMPILING)
    set_source_files_properties(
        test/autosave_t.cpp
        test/coord_xml_t.cpp
        test/encoding_t.cpp
        test/grid_t.cpp
        test/image-difference.cpp
        test/locale_t.cpp
        test/map_color_t.cpp
        test/map_t.cpp
        test/object_query_t.cpp
        test/object_t.cpp
        test/path_object_t.cpp
        test/qpainter_t.cpp
        test/sensors_t.cpp
        test/symbol_set_t.cpp
        test/tools_t.cpp
        test/transform_t.cpp
        test/tst_qglobal.cpp
        test/undo_manager_t.cpp
        test/util_t.cpp
        DIRECTORY test
        PROPERTIES SKIP_LINTING 1
    )
endif()
