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


#ifndef OPENORIENTEERING_OBJECT_PROPERTIES_WIDGET_H
#define OPENORIENTEERING_OBJECT_PROPERTIES_WIDGET_H

#include <QString>
#include <QWidget>

class QFormLayout;
class QPushButton;

namespace OpenOrienteering {

class Map;
class MapEditorController;


/**
 * Displays the properties of the currently selected object.
 */
class ObjectPropertiesWidget : public QWidget
{
Q_OBJECT
public:
	/** Constructs a new object properties widget for the given map. */
	explicit ObjectPropertiesWidget(Map* map, QWidget* parent = nullptr, MapEditorController* editor = nullptr);
	
	/** Destroys the widget. */
	~ObjectPropertiesWidget() override;
	
signals:
	/** Indicates that the user wants to add a node to the selected object. */
	void addNodeRequested();
	
	/** Indicates that the user wants to delete a node of the selected object. */
	void deleteNodeRequested();
	
	/** Indicates that the user wants to add or remove a border of the selected area. */
	void borderRequested();
	
public slots:
	/**
	 * Updates the widget from the current object selection.
	 */
	void objectSelectionChanged();
	
protected:
	/** Removes all rows from the form. */
	void clearRows();
	
	/** Adds a property row to the form. */
	void addRow(const QString& name, const QString& value);
	
	/** Adds a message row spanning the whole form. */
	void addMessage(const QString& message);
	
	/** Updates the enabled state of the object action buttons. */
	void updateNodeButtons();
	
	/** Formats a length in map millimeters and real-world meters. */
	QString lengthText(qreal paper_length) const;
	
	/** Formats an area in map square millimeters and real-world square meters. */
	QString areaText(qreal paper_area) const;
	
	/** Formats a map coordinate in millimeters. */
	QString coordinateText(qreal value) const;
	
private:
	Map* map;
	MapEditorController* editor;
	QFormLayout* form_layout;
	QPushButton* add_node_button;
	QPushButton* delete_node_button;
	QPushButton* border_button;
};


}  // namespace OpenOrienteering

#endif // OPENORIENTEERING_OBJECT_PROPERTIES_WIDGET_H
