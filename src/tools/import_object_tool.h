/*
 *    Copyright 2026
 *
 *    This file is part of OpenOrienteering.
 *
 *    OpenOrienteering is free software: you can redistribute it and/or modify
 *    it under the terms of the GNU General Public License as published by
 *    the Free Software Foundation, either version 3 of the License, or
 *    (at your option) any later version.
 *
 *    OpenOrienteering is distributed in the hope that it will be useful,
 *    but WITHOUT ANY WARRANTY; without even the implied warranty of
 *    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *    GNU General Public License for more details.
 *
 *    You should have received a copy of the GNU General Public License
 *    along with OpenOrienteering.  If not, see <http://www.gnu.org/licenses/>.
 */


#ifndef OPENORIENTEERING_IMPORT_OBJECT_TOOL_H
#define OPENORIENTEERING_IMPORT_OBJECT_TOOL_H

#include <memory>

#include <QObject>
#include <QString>

#include "tools/tool_base.h"

class QAction;

namespace OpenOrienteering {

class MapEditorController;
class RasterObjectExtractor;
class Symbol;
class TemplateImage;


/**
 * Interactive import of single map objects from an image template (underlay).
 *
 * A click on a visible image template finds the connected region of the
 * clicked color and creates an object with the symbol currently selected in
 * the Symbol dock: an area object with an area symbol (or a combined symbol
 * with an area part), or a line object with a line symbol (or a combined
 * symbol with a line part). For a line symbol the click is traced along the
 * skeleton of the stroke. The clicked color is the reference of the region;
 * the allowed color difference is chosen automatically from the colors of the
 * symbol set, or set with setColorTolerance(). The coordinates are transformed
 * with the current template transformation, so moved, scaled or rotated
 * templates are supported.
 */
class ImportObjectTool : public MapEditorToolBase
{
	Q_OBJECT
public:
	explicit ImportObjectTool(MapEditorController* editor, QAction* tool_action = nullptr);
	~ImportObjectTool() override;
	
	/// Returns the area or line symbol which would be used for the next click, or nullptr.
	const Symbol* targetSymbol() const;
	
	/// Returns the maximum color difference from the clicked color; 0 = automatic.
	double colorTolerance() const { return color_tolerance; }
	/// Sets the maximum color difference from the clicked color; 0 = automatic.
	void setColorTolerance(double tolerance);
	
	/// Returns the message about the last click, or an empty string.
	const QString& lastMessage() const { return last_message; }
	
signals:
	/// Emitted when the message about the last click changes.
	void statusChanged(const QString& message);
	
protected:
	void initImpl() override;
	void updateStatusText() override;
	void objectSelectionChangedImpl() override;
	void clickRelease() override;
	
private slots:
	void symbolChanged(const Symbol* symbol);
	
private:
	TemplateImage* findTemplate(const MapCoordF& map_pos) const;
	void invalidateCache();
	void setMessage(const QString& message);
	
	QString last_message;
	double color_tolerance = 0.0;
	
	// Color analysis of the template image used by the last click.
	const TemplateImage* cached_template = nullptr;
	qint64 cached_image_key = 0;
	std::unique_ptr<RasterObjectExtractor> cached_extractor;
};


}  // namespace OpenOrienteering

#endif  // OPENORIENTEERING_IMPORT_OBJECT_TOOL_H
