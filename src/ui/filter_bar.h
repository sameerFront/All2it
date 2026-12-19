#pragma once
#include <QButtonGroup>
#include <QDialog>
#include <QLabel>
#include <QToolButton>
#include <QWidget>

#include "application/settings.h"

class QComboBox;
class QLineEdit;

namespace a2::ui {

// Row below the search box: what to search (names or contents) and removable filters.
class FilterBar : public QWidget {
    Q_OBJECT
public:
    explicit FilterBar(QWidget* parent = nullptr);
    const FilterState& state() const { return state_; }
    void setState(const FilterState& s);
    bool contentMode() const;
    bool meaningMode() const;  // search by meaning; only offered when it is set up
    void setMeaningMode(bool on);
    void offerMeaning(bool on);
    void setContentMode(bool on);
    void editAdvanced();
    QToolButton* advancedButton() const { return more_; }

Q_SIGNALS:
    void changed();
    void modeChanged();

private:
    struct Choice { QString label, value; };
    QToolButton* chip(const QString& title, QString FilterState::*field, const QVector<Choice>& choices, bool custom);
    void update();
    void changeTo(QString FilterState::*field, const QString& value);
    FilterState state_;
    QToolButton *names_, *contents_, *meaning_, *more_, *reset_;
    struct Chip { QToolButton* button; QString title; QString FilterState::*field; QVector<Choice> choices; };
    QVector<Chip> chips_;
};

// Form for everything the chips do not cover.
class AdvancedFiltersDialog : public QDialog {
    Q_OBJECT
public:
    AdvancedFiltersDialog(const FilterState& s, QWidget* parent);
    FilterState result() const;

private:
    QLineEdit *extensions_, *size_, *modified_, *created_, *location_;
    QComboBox* kind_;
    QVector<QPair<QComboBox*, QString>> attributes_;
    QLabel* problem_;
};

}  // namespace a2::ui
