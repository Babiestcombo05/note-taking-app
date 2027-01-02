#include "ui/MainWindow.h"

#include <QApplication>
#include <QIcon>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    app.setApplicationDisplayName("Scripta");
    app.setWindowIcon(QIcon(":/app.png"));

    // Explicit high-contrast light styling for ALL dialogs, menus, and dropdowns
    // so text stays crisp even when Windows is in Dark Mode.
    app.setStyleSheet(
        "QDialog, QMenu {"
        "  background-color: #FFFFFF;"
        "  color: #0F172A;"
        "}"
        "QDialog QLabel, QDialog QCheckBox, QDialog QRadioButton {"
        "  color: #0F172A;"
        "  font-size: 13px;"
        "}"
        "QDialog QPushButton {"
        "  background-color: #F1F5F9;"
        "  color: #0F172A;"
        "  border: 1px solid #CBD5E1;"
        "  border-radius: 7px;"
        "  padding: 6px 12px;"
        "  font-size: 13px;"
        "}"
        "QDialog QPushButton:hover { background-color: #E2E8F0; }"
        "QDialog QPushButton#primaryBtn {"
        "  background-color: #2563EB;"
        "  color: #FFFFFF;"
        "  border-color: #2563EB;"
        "}"
        "QDialog QPushButton#primaryBtn:hover { background-color: #1D4ED8; }"
        "QDoubleSpinBox, QSpinBox {"
        "  background-color: #FFFFFF;"
        "  color: #0F172A;"
        "  border: 1px solid #94A3B8;"
        "  border-radius: 5px;"
        "  padding: 4px 6px;"
        "  font-size: 13px;"
        "}"
        "QComboBox {"
        "  background-color: #FFFFFF;"
        "  color: #0F172A;"
        "  border: 1px solid #CBD5E1;"
        "  border-radius: 6px;"
        "  padding: 6px 10px;"
        "  font-size: 13px;"
        "}"
        "QComboBox:hover { border-color: #94A3B8; }"
        "QComboBox::drop-down { border: none; width: 22px; }"
        "QComboBox QAbstractItemView {"
        "  background-color: #FFFFFF;"
        "  color: #0F172A;"
        "  border: 1px solid #94A3B8;"
        "  selection-background-color: #2563EB;"
        "  selection-color: #FFFFFF;"
        "  padding: 4px;"
        "  outline: 0;"
        "}"
        "QMenu {"
        "  border: 1px solid #94A3B8;"
        "  border-radius: 6px;"
        "  padding: 5px;"
        "}"
        "QMenu::item {"
        "  padding: 7px 20px 7px 12px;"
        "  color: #0F172A;"
        "  font-size: 13px;"
        "  border-radius: 5px;"
        "}"
        "QMenu::item:selected { background-color: #2563EB; color: #FFFFFF; }");

    MainWindow window;
    return app.exec();
}
