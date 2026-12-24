#pragma once
#include <QApplication>
#include <QSettings>
#include <QToolButton>

// A name that folds away what is under it; it stays that way the next time.
// key: name in the settings.
inline QToolButton *foldHead(const QString &name, const QString &key, QWidget *body)
{
    auto *head = new QToolButton;
    head->setText(u' ' + name);
    head->setCheckable(true);
    head->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    head->setAutoRaise(true);
    head->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed); // the whole row can be clicked
    head->setToolTip(QStringLiteral("Zwiń lub rozwiń"));
    head->setStyleSheet(QStringLiteral("QToolButton { border: none; border-radius: 4px; padding: 3px 2px; text-align: left }"
                                       "QToolButton:hover { background: rgba(128, 128, 128, 60) }"));
    QFont bold = QApplication::font();
    bold.setBold(true);
    head->setFont(bold);
    head->setIconSize(QSize(10, 10));
    const QString setting = QStringLiteral("panel/") + key;
    const bool open = QSettings().value(setting, true).toBool();
    head->setChecked(open);
    head->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
    if (!open)
        body->hide();
    QObject::connect(head, &QToolButton::toggled, body, [head, body, setting](bool on) {
        head->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
        body->setVisible(on);
        QSettings().setValue(setting, on);
    });
    return head;
}
