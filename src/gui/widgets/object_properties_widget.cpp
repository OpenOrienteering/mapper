/*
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


#include "object_properties_widget.h"

#include <cmath>

#include <QtMath>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLatin1Char>
#include <QLatin1String>
#include <QLocale>
#include <QPushButton>
#include <QVBoxLayout>

#include "core/map.h"
#include "core/objects/object.h"
#include "core/objects/text_object.h"
#include "core/symbols/symbol.h"
#include "tools/edit_point_tool.h"


namespace OpenOrienteering {

namespace {

QString objectTypeName(Object::Type type)
{
	switch (type)
	{
	case Object::Point:
		return ObjectPropertiesWidget::tr("Point");
	case Object::Path:
		return ObjectPropertiesWidget::tr("Path");
	case Object::Text:
		return ObjectPropertiesWidget::tr("Text");
	}
	return QString{};
}

QString symbolTypeName(Symbol::Type type)
{
	switch (type)
	{
	case Symbol::Point:
		return ObjectPropertiesWidget::tr("Point");
	case Symbol::Line:
		return ObjectPropertiesWidget::tr("Line");
	case Symbol::Area:
		return ObjectPropertiesWidget::tr("Area");
	case Symbol::Text:
		return ObjectPropertiesWidget::tr("Text");
	case Symbol::Combined:
		return ObjectPropertiesWidget::tr("Combined");
	default:
		return QString{};
	}
}

QString horizontalAlignmentName(TextObject::HorizontalAlignment alignment)
{
	switch (alignment)
	{
	case TextObject::AlignLeft:
		return ObjectPropertiesWidget::tr("Left");
	case TextObject::AlignHCenter:
		return ObjectPropertiesWidget::tr("Center");
	case TextObject::AlignRight:
		return ObjectPropertiesWidget::tr("Right");
	}
	return QString{};
}

QString verticalAlignmentName(TextObject::VerticalAlignment alignment)
{
	switch (alignment)
	{
	case TextObject::AlignBaseline:
		return ObjectPropertiesWidget::tr("Baseline");
	case TextObject::AlignTop:
		return ObjectPropertiesWidget::tr("Top");
	case TextObject::AlignVCenter:
		return ObjectPropertiesWidget::tr("Center");
	case TextObject::AlignBottom:
		return ObjectPropertiesWidget::tr("Bottom");
	}
	return QString{};
}

qreal normalizedDegrees(qreal radians)
{
	auto degrees = std::fmod(qRadiansToDegrees(radians), 360.0);
	if (degrees < 0.0)
		degrees += 360.0;
	if (degrees < 0.005 || degrees > 359.995)
		degrees = 0.0;
	return degrees;
}

}  // namespace


ObjectPropertiesWidget::ObjectPropertiesWidget(Map* map, QWidget* parent, MapEditorController* editor)
 : QWidget(parent),
   map(map),
   editor(editor),
   form_layout(new QFormLayout()),
   add_node_button(new QPushButton(tr("Add node"), this)),
   delete_node_button(new QPushButton(tr("Delete node"), this)),
   border_button(new QPushButton(tr("Add/remove border"), this))
{
	form_layout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	form_layout->setRowWrapPolicy(QFormLayout::WrapLongRows);
	
	add_node_button->setObjectName(QStringLiteral("objectPropertiesAddNodeButton"));
	add_node_button->setToolTip(tr("Insert a node into the selected line or area by clicking on the object (same as Ctrl-click)"));
	delete_node_button->setObjectName(QStringLiteral("objectPropertiesDeleteNodeButton"));
	delete_node_button->setToolTip(tr("Delete a node of the selected line or area by clicking on the node (same as Ctrl-click)"));
	border_button->setObjectName(QStringLiteral("objectPropertiesBorderButton"));
	border_button->setToolTip(tr("Add or remove the border along an edge of the selected area by clicking on that edge"));
	
	connect(add_node_button, &QPushButton::clicked, this, &ObjectPropertiesWidget::addNodeRequested);
	connect(delete_node_button, &QPushButton::clicked, this, &ObjectPropertiesWidget::deleteNodeRequested);
	connect(border_button, &QPushButton::clicked, this, &ObjectPropertiesWidget::borderRequested);
	
	auto* buttons_layout = new QHBoxLayout();
	buttons_layout->addWidget(add_node_button);
	buttons_layout->addWidget(delete_node_button);
	buttons_layout->addWidget(border_button);
	buttons_layout->addStretch();
	
	auto* layout = new QVBoxLayout(this);
	layout->addLayout(form_layout);
	layout->addLayout(buttons_layout);
	
	connect(map, &Map::objectSelectionChanged, this, &ObjectPropertiesWidget::objectSelectionChanged);
	connect(map, &Map::selectedObjectEdited, this, &ObjectPropertiesWidget::objectSelectionChanged);
	connect(map, &Map::symbolChanged, this, &ObjectPropertiesWidget::objectSelectionChanged);
	
	objectSelectionChanged();
}

ObjectPropertiesWidget::~ObjectPropertiesWidget() = default;

void ObjectPropertiesWidget::clearRows()
{
	while (auto* item = form_layout->takeAt(0))
	{
		delete item->widget();
		delete item;
	}
}

void ObjectPropertiesWidget::addRow(const QString& name, const QString& value)
{
	auto* name_label = new QLabel(name);
	auto* value_label = new QLabel(value);
	value_label->setTextFormat(Qt::PlainText);
	value_label->setWordWrap(true);
	value_label->setTextInteractionFlags(Qt::TextSelectableByMouse);
	form_layout->addRow(name_label, value_label);
}

void ObjectPropertiesWidget::addMessage(const QString& message)
{
	auto* label = new QLabel(message);
	label->setTextFormat(Qt::PlainText);
	label->setWordWrap(true);
	form_layout->addRow(label);
}

QString ObjectPropertiesWidget::lengthText(qreal paper_length) const
{
	QString text = locale().toString(paper_length, 'f', 2)
	               + QLatin1Char(' ') + tr("mm", "millimeters");
	const auto scale = map ? map->getScaleDenominator() : 0;
	if (scale > 0)
	{
		const auto real_length = paper_length * 0.001 * scale;
		text += QLatin1String(" (") + locale().toString(real_length, 'f', 0)
		        + QLatin1Char(' ') + tr("m", "meters") + QLatin1Char(')');
	}
	return text;
}

QString ObjectPropertiesWidget::areaText(qreal paper_area) const
{
	QString text = locale().toString(paper_area, 'f', 2)
	               + QLatin1Char(' ') + tr("mm²", "square millimeters");
	const auto scale = map ? map->getScaleDenominator() : 0;
	if (scale > 0)
	{
		const auto paper_to_real = 0.001 * scale;
		const auto real_area = paper_area * paper_to_real * paper_to_real;
		text += QLatin1String(" (") + locale().toString(real_area, 'f', 0)
		        + QLatin1Char(' ') + tr("m²", "square meters") + QLatin1Char(')');
	}
	return text;
}

QString ObjectPropertiesWidget::coordinateText(qreal value) const
{
	return locale().toString(value, 'f', 2)
	       + QLatin1Char(' ') + tr("mm", "millimeters");
}

void ObjectPropertiesWidget::updateNodeButtons()
{
	bool can_add_node = false;
	bool can_delete_node = false;
	bool can_toggle_border = false;
	
	if (map && map->getNumSelectedObjects() == 1)
	{
		const auto* object = map->getFirstSelectedObject();
		if (object && object->getType() == Object::Path)
		{
			const auto* path = object->asPath();
			can_add_node = !path->parts().empty();
			can_delete_node = EditPointTool::canDeleteNode(path);
			const auto* symbol = path->getSymbol();
			can_toggle_border = symbol && (symbol->getContainedTypes() & Symbol::Area);
		}
	}
	
	add_node_button->setEnabled(can_add_node);
	delete_node_button->setEnabled(can_delete_node);
	border_button->setEnabled(can_toggle_border);
}

void ObjectPropertiesWidget::objectSelectionChanged()
{
	clearRows();
	updateNodeButtons();
	
	const int count = map ? map->getNumSelectedObjects() : 0;
	if (count == 0)
	{
		addMessage(tr("No object selected."));
		return;
	}
	if (count > 1)
	{
		addMessage(tr("%n object(s) selected.", nullptr, count)
		           + QLatin1Char(' ') + tr("Select a single object to show its properties."));
		return;
	}
	
	const auto* object = map->getFirstSelectedObject();
	Q_ASSERT(object);
	if (!object)
		return;
	
	object->update();
	const auto* symbol = object->getSymbol();
	
	if (symbol)
	{
		addRow(tr("Symbol"), symbol->getNumberAndPlainTextName());
		addRow(tr("Symbol type"), symbolTypeName(symbol->getType()));
	}
	addRow(tr("Object type"), objectTypeName(object->getType()));
	addRow(tr("Rotation"), tr("%1°").arg(locale().toString(normalizedDegrees(object->getRotation()), 'f', 2)));
	
	const auto extent = object->getExtent();
	if (extent.isValid())
	{
		addRow(tr("Width"), lengthText(extent.width()));
		addRow(tr("Height"), lengthText(extent.height()));
	}
	
	switch (object->getType())
	{
	case Object::Point:
	{
		const auto coord = object->asPoint()->getCoordF();
		addRow(tr("X position"), coordinateText(coord.x()));
		addRow(tr("Y position"), coordinateText(coord.y()));
		break;
	}
	case Object::Path:
	{
		const auto* path = object->asPath();
		const bool is_area = symbol && (symbol->getContainedTypes() & Symbol::Area);
		addRow(is_area ? tr("Boundary length") : tr("Length"), lengthText(path->getPaperLength()));
		if (is_area)
			addRow(tr("Area"), areaText(path->calculatePaperArea()));
		addRow(tr("Points"), locale().toString(static_cast<qlonglong>(path->getCoordinateCount())));
		const auto num_parts = path->parts().size();
		if (num_parts > 1)
			addRow(tr("Parts"), locale().toString(static_cast<qlonglong>(num_parts)));
		if (num_parts == 1)
			addRow(tr("Closed"), path->parts().front().isClosed() ? tr("Yes") : tr("No"));
		break;
	}
	case Object::Text:
	{
		const auto* text = object->asText();
		addRow(tr("Text"), text->getText());
		addRow(tr("Horizontal alignment"), horizontalAlignmentName(text->getHorizontalAlignment()));
		addRow(tr("Vertical alignment"), verticalAlignmentName(text->getVerticalAlignment()));
		break;
	}
	}
	
	if (symbol && !symbol->getDescription().isEmpty())
		addRow(tr("Description"), symbol->getDescription());
}


}  // namespace OpenOrienteering
