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

#include "import/raster_reference_dialog.h"

#include <algorithm>
#include <cmath>
#include <functional>

#include <Qt>
#include <QtGlobal>
#include <QAbstractButton>
#include <QApplication>
#include <QColor>
#include <QDialogButtonBox>
#include <QEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QPalette>
#include <QPen>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QWheelEvent>


namespace OpenOrienteering {

/**
 * A square button showing a color.
 *
 * Swatches show a palette color and the number of its representative symbol.
 * Sample squares are either empty (drawn as a crossed out square) or filled
 * with a sampled color. Unmatched color squares show image colors which do
 * not match any reference. The selection is drawn as a frame around the
 * color so that the color itself stays visible.
 */
class ColorSquare : public QAbstractButton
{
public:
	enum Kind
	{
		Swatch,
		Slot,
		Unmatched
	};
	
	explicit ColorSquare(Kind kind, QWidget* parent = nullptr)
	 : QAbstractButton(parent), kind(kind), empty(kind == Slot)
	{
		setFocusPolicy(Qt::NoFocus);
		setCursor(Qt::PointingHandCursor);
	}
	
	void setColor(QRgb new_color)
	{
		color = new_color & 0xFFFFFFu;
		update();
	}
	
	void setEmpty(bool value)
	{
		empty = value;
		update();
	}
	
	void setSelected(bool value)
	{
		selected = value;
		update();
	}
	
	void setLabel(const QString& value)
	{
		label = value;
		update();
	}
	
	std::function<void()> on_right_click;
	
	QSize sizeHint() const override
	{
		if (kind == Swatch)
			return QSize(46, 46);
		if (kind == Slot)
			return QSize(22, 22);
		return QSize(26, 26);
	}
	
protected:
	void enterEvent(QEvent*) override
	{
		hovered = true;
		update();
	}
	
	void leaveEvent(QEvent*) override
	{
		hovered = false;
		update();
	}
	
	void mousePressEvent(QMouseEvent* event) override
	{
		if (event->button() == Qt::RightButton)
		{
			if (on_right_click)
				on_right_click();
			event->accept();
			return;
		}
		QAbstractButton::mousePressEvent(event);
	}
	
	void paintEvent(QPaintEvent*) override
	{
		QPainter painter(this);
		QRectF const frame = QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0);
		if (frame.width() <= 0.0 || frame.height() <= 0.0)
			return;
		
		auto const highlight = palette().color(QPalette::Highlight);
		auto const border = selected ? highlight : (hovered ? highlight.lighter(130) : QColor(110, 110, 110));
		auto const border_width = selected ? 2.0 : 1.0;
		
		if (kind == Swatch || ((kind == Slot || kind == Unmatched) && !empty))
		{
			painter.fillRect(frame, QColor::fromRgb(color));
		}
		else
		{
			painter.fillRect(frame, palette().color(QPalette::Window));
			// An empty sample is a crossed out square.
			auto const inset = frame.adjusted(4.0, 4.0, -4.0, -4.0);
			painter.setPen(QPen(QColor(150, 150, 150), 1.0));
			painter.drawLine(inset.topLeft(), inset.bottomRight());
			painter.drawLine(inset.topRight(), inset.bottomLeft());
		}
		
		painter.setPen(QPen(border, border_width));
		painter.setBrush(Qt::NoBrush);
		painter.drawRect(frame.adjusted(border_width / 2.0, border_width / 2.0,
		                                -border_width / 2.0, -border_width / 2.0));
		
		if (kind == Swatch && !label.isEmpty())
		{
			auto const swatch_color = QColor::fromRgb(color);
			auto const luminance = 0.299 * swatch_color.red() + 0.587 * swatch_color.green() + 0.114 * swatch_color.blue();
			auto font = painter.font();
			font.setBold(true);
			font.setPixelSize(10);
			if (label.size() > 4)
				font.setPixelSize(9);
			painter.setFont(font);
			painter.setPen(luminance < 128.0 ? Qt::white : Qt::black);
			painter.drawText(frame, Qt::AlignCenter, label);
		}
	}
	
private:
	Kind kind;
	QRgb color = 0;
	bool empty = true;
	bool selected = false;
	bool hovered = false;
	QString label;
};


/**
 * Displays the map image with a crosshair in the center.
 *
 * Dragging with the mouse pans the map, the mouse wheel and the zoom buttons
 * change the scale while the image point under the crosshair stays in place.
 * Every pixel of the image, including the corners, can be moved under the
 * crosshair.
 */
class ReferenceImageView : public QWidget
{
public:
	explicit ReferenceImageView(QWidget* parent = nullptr)
	 : QWidget(parent)
	{
		setFocusPolicy(Qt::NoFocus);
		setCursor(Qt::OpenHandCursor);
	}
	
	void setImage(const QImage& new_image)
	{
		image = new_image;
		center = QPointF(image.width() / 2.0, image.height() / 2.0);
		fit_pending = true;
		update();
	}
	
	double zoomLevel() const
	{
		return zoom;
	}
	
	QPoint centerPixel() const
	{
		if (image.isNull())
			return QPoint();
		auto const x = std::clamp(int(std::floor(center.x())), 0, image.width() - 1);
		auto const y = std::clamp(int(std::floor(center.y())), 0, image.height() - 1);
		return QPoint(x, y);
	}
	
	void centerOnPixel(const QPoint& pixel)
	{
		if (image.isNull())
			return;
		auto const x = std::clamp(pixel.x(), 0, image.width() - 1);
		auto const y = std::clamp(pixel.y(), 0, image.height() - 1);
		setCenter(QPointF(x + 0.5, y + 0.5));
	}
	
	void setCenter(QPointF new_center)
	{
		if (image.isNull())
			return;
		new_center.setX(std::clamp(new_center.x(), 0.5, std::max(0.5, image.width() - 0.5)));
		new_center.setY(std::clamp(new_center.y(), 0.5, std::max(0.5, image.height() - 0.5)));
		if (new_center == center)
			return;
		center = new_center;
		update();
		if (on_view_changed)
			on_view_changed();
	}
	
	void zoomBy(double factor)
	{
		if (image.isNull())
			return;
		auto const new_zoom = std::clamp(zoom * factor, 0.01, 64.0);
		if (std::abs(new_zoom - zoom) < 1e-9)
			return;
		zoom = new_zoom;
		fit_pending = false;
		update();
		if (on_view_changed)
			on_view_changed();
	}
	
	void zoomFit()
	{
		if (image.isNull() || width() <= 0 || height() <= 0)
		{
			fit_pending = true;
			return;
		}
		auto const fit = std::min(double(width()) / double(image.width()),
		                          double(height()) / double(image.height()));
		zoom = std::clamp(fit, 0.01, 64.0);
		center = QPointF(image.width() / 2.0, image.height() / 2.0);
		fit_pending = false;
		update();
		if (on_view_changed)
			on_view_changed();
	}
	
	std::function<void()> on_view_changed;
	
protected:
	void paintEvent(QPaintEvent* event) override
	{
		QPainter painter(this);
		painter.fillRect(rect(), palette().color(QPalette::Window).darker(120));
		if (image.isNull())
			return;
		
		auto const z = zoom;
		QPointF const origin(width() / 2.0 - center.x() * z, height() / 2.0 - center.y() * z);
		auto const exposed = event->rect();
		auto const sx0 = std::max(0, int(std::floor((exposed.left() - origin.x()) / z)));
		auto const sy0 = std::max(0, int(std::floor((exposed.top() - origin.y()) / z)));
		auto const sx1 = std::min(image.width(), int(std::ceil((exposed.right() + 1 - origin.x()) / z)));
		auto const sy1 = std::min(image.height(), int(std::ceil((exposed.bottom() + 1 - origin.y()) / z)));
		if (sx1 > sx0 && sy1 > sy0)
		{
			painter.setRenderHint(QPainter::SmoothPixmapTransform, z < 1.0);
			QRectF const target(origin.x() + sx0 * z, origin.y() + sy0 * z,
			                    (sx1 - sx0) * z, (sy1 - sy0) * z);
			painter.drawImage(target, image, QRect(sx0, sy0, sx1 - sx0, sy1 - sy0));
		}
		
		auto const pixel = centerPixel();
		if (z >= 4.0)
		{
			QRectF const pixel_rect(origin.x() + pixel.x() * z, origin.y() + pixel.y() * z, z, z);
			painter.setPen(QPen(QColor(255, 255, 255), 1.0));
			painter.setBrush(Qt::NoBrush);
			painter.drawRect(pixel_rect);
		}
		
		QPointF const c(width() / 2.0, height() / 2.0);
		constexpr double arm = 14.0;
		auto const drawCross = [&painter, &c](const QColor& color, double pen_width, double gap) {
			painter.setPen(QPen(color, pen_width));
			painter.drawLine(QPointF(c.x() - arm, c.y()), QPointF(c.x() - gap, c.y()));
			painter.drawLine(QPointF(c.x() + gap, c.y()), QPointF(c.x() + arm, c.y()));
			painter.drawLine(QPointF(c.x(), c.y() - arm), QPointF(c.x(), c.y() - gap));
			painter.drawLine(QPointF(c.x(), c.y() + gap), QPointF(c.x(), c.y() + arm));
		};
		drawCross(Qt::white, 3.0, 4.0);
		drawCross(Qt::black, 1.0, 5.0);
	}
	
	void resizeEvent(QResizeEvent* event) override
	{
		QWidget::resizeEvent(event);
		if (fit_pending)
			zoomFit();
	}
	
	void mousePressEvent(QMouseEvent* event) override
	{
		if (event->button() != Qt::LeftButton)
			return;
		dragging = true;
		last_drag_position = event->pos();
		setCursor(Qt::ClosedHandCursor);
		event->accept();
	}
	
	void mouseMoveEvent(QMouseEvent* event) override
	{
		if (!dragging)
			return;
		auto const delta = event->pos() - last_drag_position;
		if (delta.isNull())
			return;
		last_drag_position = event->pos();
		setCenter(center - QPointF(delta.x() / zoom, delta.y() / zoom));
	}
	
	void mouseReleaseEvent(QMouseEvent* event) override
	{
		if (event->button() != Qt::LeftButton)
			return;
		dragging = false;
		setCursor(Qt::OpenHandCursor);
	}
	
	void wheelEvent(QWheelEvent* event) override
	{
		if (event->angleDelta().y() == 0)
			return;
		zoomBy(std::pow(1.25, event->angleDelta().y() / 120.0));
		event->accept();
	}
	
private:
	QImage image;
	QPointF center;
	double zoom = 1.0;
	bool fit_pending = true;
	bool dragging = false;
	QPoint last_drag_position;
};


RasterReferenceDialog::RasterReferenceDialog(const QImage& image,
                                             const QList<RasterMapImporter::PaletteColor>& palette,
                                             const QList<RasterMapImporter::ColorReference>& initial_references,
                                             QWidget* parent)
: QDialog(parent, Qt::WindowSystemMenuHint | Qt::WindowTitleHint)
, image(image)
, palette(palette)
, default_references(initial_references)
{
	setWindowTitle(tr("Reference colors"));
	setMinimumSize(900, 560);
	resize(1120, 720);
	
	QApplication::setOverrideCursor(Qt::WaitCursor);
	color_counts.reserve(1024);
	for (int y = 0; y < image.height(); ++y)
	{
		auto const* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
		for (int x = 0; x < image.width(); ++x)
			++color_counts[line[x] & 0xFFFFFFu];
	}
	total_pixels = qint64(image.width()) * qint64(image.height());
	QApplication::restoreOverrideCursor();
	
	loadSuggested();
	
	auto* main_layout = new QHBoxLayout();
	
	// Left panel: palette colors with sample squares, unmatched colors, actions.
	auto* side_panel = new QWidget(this);
	side_panel->setMinimumWidth(390);
	side_panel->setMaximumWidth(470);
	auto* side_layout = new QVBoxLayout(side_panel);
	side_layout->setContentsMargins(0, 0, 0, 0);
	
	hint_label = new QLabel(tr("Select a sample square, move the map with the mouse so that the wanted color is under "
	                           "the crosshair, then click Pick on Map. Click a filled square to show its color on the "
	                           "map; right-click it to clear."), side_panel);
	hint_label->setWordWrap(true);
	side_layout->addWidget(hint_label);
	
	auto* palette_container = new QWidget(this);
	auto* palette_layout = new QVBoxLayout(palette_container);
	palette_layout->setContentsMargins(4, 4, 4, 4);
	palette_layout->setSpacing(4);
	palette_scroll = new QScrollArea(side_panel);
	palette_scroll->setObjectName(QStringLiteral("referencePaletteScroll"));
	palette_scroll->setWidget(palette_container);
	palette_scroll->setWidgetResizable(true);
	palette_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	side_layout->addWidget(palette_scroll, 1);
	
	swatches.resize(palette.size());
	slot_widgets.resize(palette.size());
	for (int i = 0; i < palette.size(); ++i)
	{
		auto* row_widget = new QWidget(palette_container);
		auto* row_layout = new QHBoxLayout(row_widget);
		row_layout->setContentsMargins(0, 0, 0, 0);
		row_layout->setSpacing(3);
		
		auto* swatch = new ColorSquare(ColorSquare::Swatch, row_widget);
		swatch->setObjectName(QStringLiteral("referenceSwatch"));
		swatch->setProperty("paletteIndex", i);
		swatch->setFixedSize(46, 46);
		swatch->setColor(palette[i].rgb);
		swatch->setLabel(palette[i].symbol_code);
		QObject::connect(swatch, &QAbstractButton::clicked, this, [this, i]() { swatchClicked(i); });
		row_layout->addWidget(swatch);
		row_layout->addSpacing(3);
		swatches[i] = swatch;
		
		slot_widgets[i].resize(slot_count);
		for (int s = 0; s < slot_count; ++s)
		{
			auto* slot_widget = new ColorSquare(ColorSquare::Slot, row_widget);
			slot_widget->setObjectName(QStringLiteral("referenceSlot"));
			slot_widget->setProperty("paletteIndex", i);
			slot_widget->setProperty("slotIndex", s);
			slot_widget->setFixedSize(22, 22);
			QObject::connect(slot_widget, &QAbstractButton::clicked, this, [this, i, s]() { slotClicked(i, s); });
			slot_widget->on_right_click = [this, i, s]() { clearSlot(i, s); };
			row_layout->addWidget(slot_widget);
			slot_widgets[i][s] = slot_widget;
		}
		row_layout->addStretch(1);
		palette_layout->addWidget(row_widget);
	}
	palette_layout->addStretch(1);
	
	message_label = new QLabel(side_panel);
	message_label->setWordWrap(true);
	message_label->setMinimumHeight(18);
	side_layout->addWidget(message_label);
	
	auto* palette_actions = new QHBoxLayout();
	pick_button = new QPushButton(tr("Pick on Map"), side_panel);
	pick_button->setObjectName(QStringLiteral("pickReferenceButton"));
	pick_button->setToolTip(tr("Use the color under the crosshair for the selected sample square."));
	remove_button = new QPushButton(tr("Remove Sample"), side_panel);
	remove_button->setObjectName(QStringLiteral("removeReferenceButton"));
	remove_button->setToolTip(tr("Clear the selected sample square (or right-click a filled square)."));
	reset_button = new QPushButton(tr("Reset to Suggested"), side_panel);
	reset_button->setObjectName(QStringLiteral("resetReferencesButton"));
	palette_actions->addWidget(pick_button);
	palette_actions->addWidget(remove_button);
	palette_actions->addWidget(reset_button);
	side_layout->addLayout(palette_actions);
	
	unmatched_label = new QLabel(side_panel);
	unmatched_label->setWordWrap(true);
	side_layout->addWidget(unmatched_label);
	
	unmatched_container = new QWidget(this);
	unmatched_layout = new QGridLayout(unmatched_container);
	unmatched_layout->setContentsMargins(4, 4, 4, 4);
	unmatched_layout->setSpacing(4);
	unmatched_scroll = new QScrollArea(side_panel);
	unmatched_scroll->setObjectName(QStringLiteral("referenceUnmatchedScroll"));
	unmatched_scroll->setWidget(unmatched_container);
	unmatched_scroll->setWidgetResizable(true);
	unmatched_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	unmatched_scroll->setMaximumHeight(120);
	side_layout->addWidget(unmatched_scroll);
	
	assign_button = new QPushButton(tr("Assign to Selected Color"), side_panel);
	assign_button->setObjectName(QStringLiteral("assignUnmatchedButton"));
	assign_button->setToolTip(tr("Use the selected unmatched image color for the selected symbol set color."));
	side_layout->addWidget(assign_button);
	
	main_layout->addWidget(side_panel);
	
	// Right panel: map view with a crosshair.
	auto* image_panel = new QWidget(this);
	auto* image_layout = new QVBoxLayout(image_panel);
	image_layout->setContentsMargins(0, 0, 0, 0);
	
	auto* zoom_row = new QHBoxLayout();
	auto* zoom_out_button = new QPushButton(tr("Zoom Out"), image_panel);
	zoom_out_button->setObjectName(QStringLiteral("zoomOutReferenceButton"));
	auto* zoom_in_button = new QPushButton(tr("Zoom In"), image_panel);
	zoom_in_button->setObjectName(QStringLiteral("zoomInReferenceButton"));
	auto* zoom_fit_button = new QPushButton(tr("Fit"), image_panel);
	zoom_fit_button->setObjectName(QStringLiteral("zoomFitReferenceButton"));
	zoom_label = new QLabel(image_panel);
	status_label = new QLabel(image_panel);
	status_label->setMinimumWidth(170);
	status_label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
	zoom_row->addWidget(zoom_out_button);
	zoom_row->addWidget(zoom_in_button);
	zoom_row->addWidget(zoom_fit_button);
	zoom_row->addWidget(zoom_label);
	zoom_row->addStretch(1);
	zoom_row->addWidget(status_label);
	image_layout->addLayout(zoom_row);
	
	view = new ReferenceImageView(this);
	view->setObjectName(QStringLiteral("referenceView"));
	view->setMinimumSize(320, 320);
	view->setImage(image);
	view->on_view_changed = [this]() { updateViewLabels(); };
	image_layout->addWidget(view, 1);
	
	main_layout->addWidget(image_panel, 1);
	
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
	buttons->button(QDialogButtonBox::Ok)->setText(tr("Continue"));
	connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
	auto* outer_layout = new QVBoxLayout(this);
	outer_layout->addLayout(main_layout, 1);
	outer_layout->addWidget(buttons);
	
	connect(zoom_in_button, &QPushButton::clicked, this, &RasterReferenceDialog::zoomInClicked);
	connect(zoom_out_button, &QPushButton::clicked, this, &RasterReferenceDialog::zoomOutClicked);
	connect(zoom_fit_button, &QPushButton::clicked, this, &RasterReferenceDialog::zoomFitClicked);
	connect(pick_button, &QPushButton::clicked, this, &RasterReferenceDialog::pickClicked);
	connect(remove_button, &QPushButton::clicked, this, &RasterReferenceDialog::removeClicked);
	connect(assign_button, &QPushButton::clicked, this, &RasterReferenceDialog::assignClicked);
	connect(reset_button, &QPushButton::clicked, this, &RasterReferenceDialog::resetClicked);
	
	updateCounts();
	updateViewLabels();
}

RasterReferenceDialog::~RasterReferenceDialog() = default;

QList<RasterMapImporter::ColorReference> RasterReferenceDialog::references() const
{
	QList<RasterMapImporter::ColorReference> result;
	for (int i = 0; i < slot_states.size() && i < palette.size(); ++i)
	{
		for (int s = 0; s < slot_states[i].size(); ++s)
		{
			if (!slot_states[i][s].filled)
				continue;
			RasterMapImporter::ColorReference reference;
			reference.sample = slot_states[i][s].sample;
			reference.palette_color = palette[i].rgb & 0xFFFFFFu;
			result.append(reference);
		}
	}
	return result;
}

QPoint RasterReferenceDialog::pixelUnderCrosshair() const
{
	return view->centerPixel();
}

void RasterReferenceDialog::centerOnPixel(const QPoint& pixel)
{
	view->centerOnPixel(pixel);
}

void RasterReferenceDialog::loadSuggested()
{
	slot_states.resize(palette.size());
	for (int i = 0; i < palette.size(); ++i)
	{
		slot_states[i].resize(slot_count);
		for (int s = 0; s < slot_count; ++s)
			slot_states[i][s] = SlotState();
	}
	for (auto const& reference : default_references)
	{
		auto const palette_color = reference.palette_color & 0xFFFFFFu;
		for (int i = 0; i < palette.size(); ++i)
		{
			if ((palette[i].rgb & 0xFFFFFFu) != palette_color)
				continue;
			for (int s = 0; s < slot_count; ++s)
			{
				if (slot_states[i][s].filled)
					continue;
				slot_states[i][s].filled = true;
				slot_states[i][s].sample = reference.sample & 0xFFFFFFu;
				slot_states[i][s].has_position = false;
				break;
			}
			break;
		}
	}
	selected_palette = -1;
	selected_slot = -1;
	selected_unmatched = -1;
}

void RasterReferenceDialog::updateCounts()
{
	QList<QPair<QRgb, int>> all_unmatched;
	match_counts = RasterMapImporter::referenceMatchCounts(color_counts, palette, references(), &all_unmatched);
	matched_pixels = 0;
	for (auto const count : match_counts)
		matched_pixels += count;
	
	auto const threshold = qMax<qint64>(64, total_pixels / 10000);
	unmatched_colors.clear();
	for (auto const& entry : all_unmatched)
	{
		if (entry.second < threshold)
			break;
		unmatched_colors.append(entry);
		if (unmatched_colors.size() >= 100)
			break;
	}
	if (selected_unmatched >= unmatched_colors.size())
		selected_unmatched = -1;
	
	QString summary = tr("Matched %1% of the image pixels.").arg(
	    total_pixels > 0 ? 100.0 * double(matched_pixels) / double(total_pixels) : 0.0, 0, 'f', 1);
	if (!unmatched_colors.isEmpty())
	{
		summary += QLatin1Char(' ');
		summary += tr("%1 unmatched image color(s): click one to show it on the map, then assign it to a color.").arg(unmatched_colors.size());
	}
	unmatched_label->setText(summary);
	
	rebuildUnmatched();
	updateVisuals();
	updateButtons();
}

void RasterReferenceDialog::rebuildUnmatched()
{
	while (auto* item = unmatched_layout->takeAt(0))
	{
		delete item->widget();
		delete item;
	}
	unmatched_squares.clear();
	constexpr int columns = 10;
	for (int i = 0; i < unmatched_colors.size(); ++i)
	{
		auto const color = unmatched_colors[i].first;
		auto const count = unmatched_colors[i].second;
		auto* square = new ColorSquare(ColorSquare::Unmatched, unmatched_container);
		square->setObjectName(QStringLiteral("referenceUnmatched"));
		square->setProperty("unmatchedIndex", i);
		square->setFixedSize(26, 26);
		square->setEmpty(false);
		square->setColor(color);
		QString tooltip = QStringLiteral("#%1").arg(color & 0xFFFFFFu, 6, 16, QLatin1Char('0'));
		auto const percent = total_pixels > 0 ? 100.0 * double(count) / double(total_pixels) : 0.0;
		tooltip += QStringLiteral(" — ");
		tooltip += tr("%1 pixels (%2%)").arg(count).arg(percent, 0, 'f', 1);
		tooltip += QLatin1Char('\n');
		tooltip += tr("Click to show this color on the map.");
		square->setToolTip(tooltip);
		square->setSelected(i == selected_unmatched);
		QObject::connect(square, &QAbstractButton::clicked, this, [this, i]() { unmatchedClicked(i); });
		unmatched_layout->addWidget(square, i / columns, i % columns);
		unmatched_squares.append(square);
	}
}

QString RasterReferenceDialog::slotTooltip(int palette_index, int slot_index) const
{
	auto const& state = slot_states[palette_index][slot_index];
	if (!state.filled)
		return tr("Empty sample. Select this square, position the map under the crosshair and click Pick on Map.");
	auto const color = state.sample & 0xFFFFFFu;
	QString text = QStringLiteral("#%1").arg(color, 6, 16, QLatin1Char('0'));
	auto const count = color_counts.value(color);
	auto const percent = total_pixels > 0 ? 100.0 * double(count) / double(total_pixels) : 0.0;
	text += QStringLiteral(" — ");
	text += tr("%1 pixels (%2%)").arg(count).arg(percent, 0, 'f', 1);
	text += QLatin1Char('\n');
	text += tr("Click to show this color on the map; right-click to clear.");
	return text;
}

void RasterReferenceDialog::updateVisuals()
{
	for (int i = 0; i < palette.size() && i < swatches.size(); ++i)
	{
		auto* swatch = swatches[i];
		swatch->setSelected(i == selected_palette);
		QString title = palette[i].symbol_name.isEmpty() ? palette[i].name : palette[i].symbol_name;
		auto const percent = total_pixels > 0 ? 100.0 * double(match_counts.value(i)) / double(total_pixels) : 0.0;
		title += QLatin1Char('\n');
		title += tr("Matched: %1 pixels (%2%)").arg(match_counts.value(i)).arg(percent, 0, 'f', 1);
		swatch->setToolTip(title);
		
		for (int s = 0; s < slot_count && s < slot_widgets[i].size(); ++s)
		{
			auto* widget = slot_widgets[i][s];
			auto const& state = slot_states[i][s];
			widget->setEmpty(!state.filled);
			if (state.filled)
				widget->setColor(state.sample);
			widget->setSelected(i == selected_palette && s == selected_slot);
			widget->setToolTip(slotTooltip(i, s));
		}
	}
	for (int i = 0; i < unmatched_squares.size(); ++i)
		unmatched_squares[i]->setSelected(i == selected_unmatched);
}

void RasterReferenceDialog::updateButtons()
{
	auto const has_slot = selected_palette >= 0 && selected_slot >= 0
	                      && selected_palette < slot_states.size() && selected_slot < slot_states[selected_palette].size();
	pick_button->setEnabled(has_slot);
	remove_button->setEnabled(has_slot && slot_states[selected_palette][selected_slot].filled);
	assign_button->setEnabled(selected_unmatched >= 0 && selected_palette >= 0 && selected_palette < palette.size());
}

void RasterReferenceDialog::updateViewLabels()
{
	if (!image.isNull())
	{
		auto const pixel = view->centerPixel();
		auto const color = image.pixel(pixel) & 0xFFFFFFu;
		QString text = QStringLiteral("%1, %2: #%3")
		                   .arg(pixel.x()).arg(pixel.y()).arg(color, 6, 16, QLatin1Char('0'));
		status_label->setText(text);
	}
	zoom_label->setText(tr("%1%").arg(qRound(view->zoomLevel() * 100.0)));
}

void RasterReferenceDialog::updateStatus(const QString& text)
{
	message_label->setText(text);
}

QPoint RasterReferenceDialog::colorPosition(QRgb color)
{
	color &= 0xFFFFFFu;
	auto const cached = color_positions.constFind(color);
	if (cached != color_positions.constEnd())
		return cached.value();
	
	QPoint first(-1, -1);
	auto const width = image.width();
	auto const height = image.height();
	for (int y = 0; y < height; ++y)
	{
		auto const* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
		for (int x = 0; x < width; ++x)
		{
			if ((line[x] & 0xFFFFFFu) != color)
				continue;
			if (first.x() < 0)
				first = QPoint(x, y);
			if (x > 0 && x + 1 < width
			    && (line[x - 1] & 0xFFFFFFu) == color && (line[x + 1] & 0xFFFFFFu) == color)
			{
				color_positions.insert(color, QPoint(x, y));
				return QPoint(x, y);
			}
		}
	}
	if (first.x() < 0)
		first = QPoint(width / 2, height / 2);
	color_positions.insert(color, first);
	return first;
}

void RasterReferenceDialog::swatchClicked(int palette_index)
{
	if (palette_index < 0 || palette_index >= slot_states.size())
		return;
	selected_palette = palette_index;
	selected_slot = 0;
	for (int s = 0; s < slot_count; ++s)
	{
		if (!slot_states[palette_index][s].filled)
		{
			selected_slot = s;
			break;
		}
	}
	updateVisuals();
	updateButtons();
}

void RasterReferenceDialog::slotClicked(int palette_index, int slot_index)
{
	if (palette_index < 0 || palette_index >= slot_states.size() || slot_index < 0 || slot_index >= slot_count)
		return;
	selected_palette = palette_index;
	selected_slot = slot_index;
	auto const& state = slot_states[palette_index][slot_index];
	if (state.filled)
	{
		auto const position = state.has_position ? state.position : colorPosition(state.sample);
		view->centerOnPixel(position);
		QString message = tr("Sample #%1 is under the crosshair.").arg(state.sample & 0xFFFFFFu, 6, 16, QLatin1Char('0'));
		updateStatus(message);
	}
	else
	{
		updateStatus(tr("Position the map under the crosshair, then click Pick on Map."));
	}
	updateVisuals();
	updateButtons();
}

void RasterReferenceDialog::unmatchedClicked(int unmatched_index)
{
	if (unmatched_index < 0 || unmatched_index >= unmatched_colors.size())
		return;
	selected_unmatched = unmatched_index;
	auto const color = unmatched_colors[unmatched_index].first;
	view->centerOnPixel(colorPosition(color));
	QString message = tr("Unmatched color #%1 is under the crosshair.").arg(color & 0xFFFFFFu, 6, 16, QLatin1Char('0'));
	updateStatus(message);
	updateVisuals();
	updateButtons();
}

void RasterReferenceDialog::removeColorEverywhere(QRgb color, int except_palette, int except_slot)
{
	color &= 0xFFFFFFu;
	for (int i = 0; i < slot_states.size(); ++i)
	{
		for (int s = 0; s < slot_states[i].size(); ++s)
		{
			if (i == except_palette && s == except_slot)
				continue;
			if (slot_states[i][s].filled && (slot_states[i][s].sample & 0xFFFFFFu) == color)
				slot_states[i][s] = SlotState();
		}
	}
}

void RasterReferenceDialog::clearSlot(int palette_index, int slot_index)
{
	if (palette_index < 0 || palette_index >= slot_states.size() || slot_index < 0 || slot_index >= slot_count)
		return;
	if (!slot_states[palette_index][slot_index].filled)
		return;
	slot_states[palette_index][slot_index] = SlotState();
	updateStatus(tr("Sample removed."));
	updateCounts();
}

void RasterReferenceDialog::zoomInClicked()
{
	view->zoomBy(1.5);
}

void RasterReferenceDialog::zoomOutClicked()
{
	view->zoomBy(1.0 / 1.5);
}

void RasterReferenceDialog::zoomFitClicked()
{
	view->zoomFit();
}

void RasterReferenceDialog::pickClicked()
{
	if (selected_palette < 0 || selected_palette >= slot_states.size() || selected_slot < 0 || selected_slot >= slot_count)
		return;
	auto const pixel = view->centerPixel();
	auto const color = image.pixel(pixel) & 0xFFFFFFu;
	
	for (int s = 0; s < slot_count; ++s)
	{
		if (s != selected_slot && slot_states[selected_palette][s].filled
		    && (slot_states[selected_palette][s].sample & 0xFFFFFFu) == color)
		{
			selected_slot = s;
			updateStatus(tr("This color is already sampled for the selected symbol set color."));
			updateVisuals();
			updateButtons();
			return;
		}
	}
	
	removeColorEverywhere(color, selected_palette, selected_slot);
	auto& state = slot_states[selected_palette][selected_slot];
	state.filled = true;
	state.sample = color;
	state.position = pixel;
	state.has_position = true;
	updateCounts();
	QString message = tr("Sampled #%1 at %2, %3.").arg(color, 6, 16, QLatin1Char('0')).arg(pixel.x()).arg(pixel.y());
	updateStatus(message);
}

void RasterReferenceDialog::removeClicked()
{
	if (selected_palette >= 0 && selected_palette < slot_states.size() && selected_slot >= 0 && selected_slot < slot_count)
		clearSlot(selected_palette, selected_slot);
}

void RasterReferenceDialog::assignClicked()
{
	if (selected_palette < 0 || selected_palette >= slot_states.size()
	    || selected_unmatched < 0 || selected_unmatched >= unmatched_colors.size())
		return;
	auto const color = unmatched_colors[selected_unmatched].first;
	auto const position = colorPosition(color);
	
	int target = -1;
	if (selected_slot >= 0 && selected_slot < slot_count && !slot_states[selected_palette][selected_slot].filled)
		target = selected_slot;
	if (target < 0)
	{
		for (int s = 0; s < slot_count; ++s)
		{
			if (!slot_states[selected_palette][s].filled)
			{
				target = s;
				break;
			}
		}
	}
	if (target < 0)
		target = selected_slot >= 0 && selected_slot < slot_count ? selected_slot : 0;
	
	removeColorEverywhere(color, selected_palette, target);
	auto& state = slot_states[selected_palette][target];
	state.filled = true;
	state.sample = color;
	state.position = position;
	state.has_position = true;
	selected_slot = target;
	selected_unmatched = -1;
	updateCounts();
	QString label = palette[selected_palette].symbol_name.isEmpty() ? palette[selected_palette].name : palette[selected_palette].symbol_name;
	QString message = tr("Assigned #%1 to %2.").arg(color, 6, 16, QLatin1Char('0')).arg(label);
	updateStatus(message);
}

void RasterReferenceDialog::resetClicked()
{
	loadSuggested();
	updateStatus(tr("Reset to the suggested reference colors."));
	updateCounts();
}


}  // namespace OpenOrienteering
