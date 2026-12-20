/*
 *    Copyright 2026 Matthias Kühlewein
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

#include "tag_remove_dialog.h"

#if QT_VERSION < QT_VERSION_CHECK(5, 14, 0)
#include <numeric>
#endif
#include <vector>

#include <Qt>
#include <QtGlobal>
#include <QAbstractButton>
#include <QChar>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLatin1String>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QString>
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
#include <QStringList>
#endif
#include <QVBoxLayout>
#include <QWidget>

#include "core/map.h"
#include "core/objects/object.h"
#include "gui/util_gui.h"
#include "undo/object_undo.h"


namespace OpenOrienteering {

TagRemoveDialog::TagRemoveDialog(QWidget* parent, Map* map)
: QDialog(parent, Qt::WindowSystemMenuHint | Qt::WindowTitleHint | Qt::WindowCloseButtonHint)
, map { map }
{
	setWindowTitle(tr("Remove object tags"));
	
	auto* search_operation_layout = new QHBoxLayout();
	search_operation_layout->addWidget(new QLabel(tr("Key")));
	compare_op = new QComboBox();
	compare_op->addItems({tr("is"), tr("is not"), tr("contains"), tr("contains not")});
	search_operation_layout->addWidget(compare_op);
	pattern_edit = new QLineEdit();
	pattern_select = new QComboBox();
	pattern_choice = new QStackedWidget();
	pattern_choice->addWidget(pattern_select);
	pattern_choice->addWidget(pattern_edit);
	
	search_operation_layout->addWidget(pattern_choice);
	
	undo_check = new QCheckBox(tr("Add undo step"));
	number_matching_objects = new QLabel();
	number_matching_keys = new QLabel();
	matching_keys_details = new QPlainTextEdit();
	matching_keys_details->setReadOnly(true);

	auto* button_box = new QDialogButtonBox();
	find_button = new QPushButton(tr("Find"));
	find_button->setEnabled(false);
	button_box->addButton(find_button, QDialogButtonBox::ActionRole);
	button_box->addButton(QDialogButtonBox::Cancel);
	remove_button = new QPushButton(QIcon(QLatin1String(":/images/delete.png")), tr("Remove"));
	remove_button->setEnabled(false);
	button_box->addButton(remove_button, QDialogButtonBox::ActionRole);
	
	auto* layout = new QVBoxLayout();
	layout->addWidget(new QLabel(tr("Remove tags from %n selected object(s)", nullptr, map->getNumSelectedObjects())));
	layout->addLayout(search_operation_layout);
	layout->addWidget(undo_check);
	layout->addItem(Util::SpacerItem::create(this));
	layout->addWidget(number_matching_objects);
	layout->addWidget(number_matching_keys);
	layout->addWidget(matching_keys_details);
	layout->addWidget(button_box);
	setLayout(layout);
	
	connect(button_box, &QDialogButtonBox::rejected, this, &QDialog::reject);
	connect(find_button, &QAbstractButton::clicked, this, &TagRemoveDialog::findClicked);
	connect(remove_button, &QAbstractButton::clicked, this, &TagRemoveDialog::removeClicked);
	connect(pattern_edit, &QLineEdit::textChanged, this, &TagRemoveDialog::textChanged);
	connect(compare_op, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &TagRemoveDialog::comboBoxChanged);
	connect(pattern_select, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &TagRemoveDialog::findClicked);
	
	comboBoxChanged();
}

TagRemoveDialog::~TagRemoveDialog() = default;


// slot
void TagRemoveDialog::textChanged(const QString& text)
{
	find_button->setEnabled(!text.trimmed().isEmpty());
	reset();
}

// slot
void TagRemoveDialog::comboBoxChanged()
{
	reset();
	const auto op = static_cast<CompareOp>(compare_op->currentIndex());
	
	pattern_choice->setCurrentIndex((op == CompareOp::Is || op == CompareOp::IsNot) ? 0 : 1);
	if (op == CompareOp::Contains || op == CompareOp::ContainsNot)
	{
		find_button->setEnabled(!pattern_edit->text().trimmed().isEmpty());
		if (!pattern_edit->text().trimmed().isEmpty())
			findClicked();
		return;
	}
	
	std::set<QString> all_keys;
	findMatchingTags(map, QString(), CompareOp::IsNot, all_keys);		// as empty keys are not possible, "QString(), CompareOp::IsNot" will match all keys
	if (!all_keys.empty())
	{
		QSignalBlocker block(pattern_select);
		pattern_select->clear();
		if (op == CompareOp::Is)
		{
			pattern_select->addItem(tr("- any key -"));
		}
		for (const auto& key : all_keys)
			pattern_select->addItem(key);
		find_button->setEnabled(true);
	}
	else
	{
		find_button->setEnabled(false);
	}
	findClicked();
}

void TagRemoveDialog::reset()
{
	number_matching_objects->clear();
	number_matching_keys->clear();
	matching_keys_details->clear();
	remove_button->setEnabled(false);
}

std::pair<QString, TagRemoveDialog::CompareOp> TagRemoveDialog::getPatternAndOperation() const
{
	QString pattern;
	auto op = static_cast<CompareOp>(compare_op->currentIndex());
	
	if (op == CompareOp::Is || op == CompareOp::IsNot)
	{
		if (op == CompareOp::Is && pattern_select->currentIndex() == 0)	// - any key -
			op = CompareOp::IsNot;
		else
			pattern = pattern_select->currentText();
	}
	else
		pattern = pattern_edit->text();

	return {pattern, op};
}

// slot
void TagRemoveDialog::findClicked()
{
	std::set<QString> matching_keys;
	
	const auto res = getPatternAndOperation();
	const auto objects_count = findMatchingTags(map, res.first, res.second, matching_keys);
	
	number_matching_objects->setText(tr("Number of matching objects: %1").arg(objects_count));
	number_matching_keys->setText(tr("%n matching key(s):", nullptr, matching_keys.size()));
	matching_keys_details->clear();
	remove_button->setEnabled(!matching_keys.empty());
	
	if (!matching_keys.empty())
	{
#if QT_VERSION < QT_VERSION_CHECK(5, 14, 0)
		QString details = std::accumulate(begin(matching_keys), 
		                                  end(matching_keys), 
		                                  QString(),
		                                  [](const QString& a, const QString& b) -> QString { return a.isEmpty() ? b : a + QChar::LineFeed + b; }
		                                 );
#else
		auto details = QStringList(matching_keys.begin(), matching_keys.end()).join(QChar::LineFeed);
#endif
		matching_keys_details->insertPlainText(details);
	}
}

// static
bool TagRemoveDialog::keyMatchesPattern(CompareOp op, const QString& key, const QString& pattern)
{
	switch (op)
	{
		case CompareOp::Is:
			return key == pattern;
		case CompareOp::IsNot:
			return key != pattern;
		case CompareOp::Contains:
			return key.contains(pattern);
		case CompareOp::ContainsNot:
			return !key.contains(pattern);
	}
	Q_UNREACHABLE();
}

// static
int TagRemoveDialog::findMatchingTags(const Map *map, const QString& pattern, CompareOp op, std::set<QString>& matching_keys)
{
	int objects_count = 0;
	matching_keys.clear();
	
	for (const auto& object : map->selectedObjects())
	{
		auto object_matched = false;
		for (const auto& tag : object->tags())
		{
			if (keyMatchesPattern(op, tag.key, pattern))
			{
				matching_keys.insert(tag.key);
				object_matched = true;
			}
		}
		if (object_matched)
			++objects_count;
	}
	return objects_count;
}

// slot
void TagRemoveDialog::removeClicked()
{
	const auto add_undo = undo_check->isChecked();
	
	auto question = tr("Do you really want to remove the object tags?");
	if (!add_undo)
		question += QChar::LineFeed + tr("This cannot be undone.");
	if (QMessageBox::question(this, tr("Remove object tags"), question, QMessageBox::Yes | QMessageBox::No) == QMessageBox::Yes)
	{
		const auto res = getPatternAndOperation();
		removeMatchingTags(map, res.first, res.second, add_undo);
		accept();
	}
}

// static
void TagRemoveDialog::removeMatchingTags(Map *map, const QString& pattern, CompareOp op, bool add_undo)
{
	ObjectTagsUndoStep* undo_step = nullptr;
	
	std::vector<QString> matching_keys;
	for (const auto& object : map->selectedObjects())
	{
		matching_keys.clear();
		for (const auto& tag : object->tags())
		{
			if (keyMatchesPattern(op, tag.key, pattern))
			{
				matching_keys.push_back(tag.key);
			}
		}
		if (add_undo && !matching_keys.empty())
		{
			if (!undo_step)
				undo_step = new ObjectTagsUndoStep(map);
			undo_step->addObject(map->getCurrentPart()->findObjectIndex(object));
		}
		for (const auto& key : matching_keys)
		{
			object->removeTag(key);
		}
	}
	if (undo_step)
		map->push(undo_step);
	map->emitSelectionEdited();
}

}  // namespace OpenOrienteering
