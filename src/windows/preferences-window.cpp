#include<QDebug>
#include <QCheckBox>
#include <QClipboard>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QUuid>
#include <QVBoxLayout>
#include <mcp/mcp-bridge.h>
#include "preferences-window.h"
#include "ui_preferences-window.h"

PreferencesWindow::PreferencesWindow(QWidget *parent) :
     QDialog(parent),
     ui(new Ui::PreferencesWindow),
     BaseContainer() {
  ui->setupUi(this);
  initializeContainer();
  setTabWidget();
  setLanguageComboBox();
  setSpeedOptimizationComboBox();
  setShareComboBox();
  setQualityComboBox();
  setPathSortComboBox();
  QFont current_font = QApplication::font();
  if(current_font.pixelSize() > 0) {
    ui->horizontalSliderFontSize->setValue(current_font.pixelSize());
    ui->labelFontSize->setText(QString::number(current_font.pixelSize()));
  }
  else {
    ui->horizontalSliderFontSize->setValue(13);
    ui->labelFontSize->setText(QString::number(13));
  }

  connect(ui->buttonBox, &QDialogButtonBox::accepted, [=](){
    QSettings settings("flux", "swiftray");
    QVariant language_code = settings.value("window/language", 0);
    QVariant font_size = settings.value("window/font_size", 0);
    if (language_code.toInt() != ui->comboBox->currentIndex() || font_size.toInt() != ui->horizontalSliderFontSize->value()) {
      settings.setValue("window/language", ui->comboBox->currentIndex());
      settings.setValue("window/font_size", ui->horizontalSliderFontSize->value());
      QMessageBox msgbox;
      msgbox.setInformativeText(tr("Please restart Swiftray to enable new settings."));
      msgbox.exec();
    }
    Q_EMIT speedModeChanged(ui->comboBoxSpeedOptimization->currentIndex());
    Q_EMIT privacyUpdate(ui->comboBoxShare->currentIndex());
    Q_EMIT canvasQualityUpdate(ui->comboBoxQuality->currentIndex());
    Q_EMIT pathSortUpdate(ui->comboBoxPathSort->currentIndex());
    if (mcp_enable_checkbox_ && mcp_port_spinbox_ && mcp_token_edit_) {
      settings.setValue("mcp/enabled", mcp_enable_checkbox_->isChecked());
      settings.setValue("mcp/port", mcp_port_spinbox_->value());
      settings.setValue("mcp/token", mcp_token_edit_->text().trimmed());
      Q_EMIT mcpSettingsChanged();
    }
  });
  connect(ui->horizontalSliderFontSize, &QAbstractSlider::valueChanged, [=](int value){
    ui->labelFontSize->setText(QString::number(value));
    QFont current_font = QApplication::font();
    current_font.setPixelSize(value);
    ui->labelFontSize->setFont(current_font);
    QApplication::setFont(current_font);
  });
}

void PreferencesWindow::setSpeedMode(bool is_high_speed) {
  ui->comboBoxSpeedOptimization->blockSignals(true);
  ui->comboBoxSpeedOptimization->setCurrentIndex(is_high_speed);
  ui->comboBoxSpeedOptimization->blockSignals(false);
}

void PreferencesWindow::setUpload(bool enable_upload) {
  ui->comboBoxShare->blockSignals(true);
  ui->comboBoxShare->setCurrentIndex(enable_upload);
  ui->comboBoxShare->blockSignals(false);
}

void PreferencesWindow::setCanvasQuality(int canvas_quality) {
  ui->comboBoxQuality->blockSignals(true);
  ui->comboBoxQuality->setCurrentIndex(canvas_quality);
  ui->comboBoxQuality->blockSignals(false);
}

void PreferencesWindow::setPathSort(int path_sort) {
  ui->comboBoxPathSort->blockSignals(true);
  ui->comboBoxPathSort->setCurrentIndex(path_sort);
  ui->comboBoxPathSort->blockSignals(false);
}

void PreferencesWindow::setLanguageComboBox() {
  ui->comboBox->addItem("English");
  // \u4e2d\u6587 為“中文”unicode
  ui->comboBox->addItem(QString::fromUtf16(u"\u4e2d\u6587"));
  // \u65e5\u672c\u8a9e 為“日本語”unicode
  ui->comboBox->addItem(QString::fromUtf16(u"\u65e5\u672c\u8a9e"));
  QSettings settings("flux", "swiftray");
  QVariant language_code = settings.value("window/language", 0);
  ui->comboBox->setCurrentIndex(language_code.toInt());
}

void PreferencesWindow::setSpeedOptimizationComboBox() {
  ui->comboBoxSpeedOptimization->addItem("Off");
  ui->comboBoxSpeedOptimization->addItem("On");
}

void PreferencesWindow::setShareComboBox() {
  ui->comboBoxShare->addItem("Off");
  ui->comboBoxShare->addItem("On");
}

void PreferencesWindow::setQualityComboBox() {
  ui->comboBoxQuality->addItem("Auto");
  ui->comboBoxQuality->addItem("Normal");
  ui->comboBoxQuality->addItem("Low");
}

void PreferencesWindow::setPathSortComboBox() {
  ui->comboBoxPathSort->addItem("Ascending Sort");
  ui->comboBoxPathSort->addItem("Nested Sort");
  ui->comboBoxPathSort->addItem("Importing Sort");
}

void PreferencesWindow::setTabWidget() {
  ui->tabWidget->removeTab(1); // hide advance tab temporarily
  setupMcpTab();
}

void PreferencesWindow::setupMcpTab() {
  QWidget *mcp_tab = new QWidget(this);
  auto *layout = new QVBoxLayout(mcp_tab);

  QSettings settings("flux", "swiftray");
  const bool enabled = settings.value("mcp/enabled", false).toBool();
  const int port = settings.value("mcp/port", McpBridge::kDefaultPort).toInt();
  const QString token = McpBridge::ensureTokenConfigured();

  mcp_enable_checkbox_ = new QCheckBox(tr("Enable Local MCP Bridge (127.0.0.1 only)"), mcp_tab);
  mcp_enable_checkbox_->setChecked(enabled);
  layout->addWidget(mcp_enable_checkbox_);

  auto *port_row = new QHBoxLayout();
  port_row->addWidget(new QLabel(tr("Port:"), mcp_tab));
  mcp_port_spinbox_ = new QSpinBox(mcp_tab);
  mcp_port_spinbox_->setRange(1024, 65535);
  mcp_port_spinbox_->setValue(port);
  port_row->addWidget(mcp_port_spinbox_);
  port_row->addStretch();
  layout->addLayout(port_row);

  auto *token_label = new QLabel(tr("Bearer Token (local auth):"), mcp_tab);
  layout->addWidget(token_label);

  auto *token_row = new QHBoxLayout();
  mcp_token_edit_ = new QLineEdit(token, mcp_tab);
  mcp_token_edit_->setReadOnly(true);
  auto *regen_btn = new QPushButton(tr("Regenerate"), mcp_tab);
  auto *copy_btn = new QPushButton(tr("Copy Config"), mcp_tab);
  token_row->addWidget(mcp_token_edit_);
  token_row->addWidget(regen_btn);
  token_row->addWidget(copy_btn);
  layout->addLayout(token_row);

  auto *note_label = new QLabel(
      tr("Phase 1 exposes canvas, layer, and G-code export tools only (no laser firing or motor motion)."),
      mcp_tab);
  note_label->setWordWrap(true);
  layout->addWidget(note_label);
  layout->addStretch();

  connect(regen_btn, &QPushButton::clicked, this, [this]() {
    QString new_token = QUuid::createUuid().toString(QUuid::Id128) +
                        QUuid::createUuid().toString(QUuid::Id128).left(16);
    mcp_token_edit_->setText(new_token);
  });

  connect(copy_btn, &QPushButton::clicked, this, [this]() {
    QJsonObject env_obj{
        {"SWIFTRAY_BRIDGE_URL", QString("http://127.0.0.1:%1").arg(mcp_port_spinbox_->value())},
        {"SWIFTRAY_BRIDGE_TOKEN", mcp_token_edit_->text()}
    };
    QApplication::clipboard()->setText(QString::fromUtf8(QJsonDocument(env_obj).toJson(QJsonDocument::Indented)));
  });

  ui->tabWidget->addTab(mcp_tab, tr("MCP Bridge"));
}

PreferencesWindow::~PreferencesWindow() {
  delete ui;
}
