#include "mainwindow.h"
#include "ui_mainwindow.h"
#include <QDesktopServices>
#include <QIcon>
#include <QToolButton>
#include <QUrl>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindow)
{
    ui->setupUi(this);
    this->setWindowTitle("PVZ修改器");
    this->resize(300, 200);

    // 初始化各个Modifier
    sunlightModifier = new SunlightModifier(this);
    coinModifier = new CoinModifier(this);
    cooldownModifier = new CooldownModifier(this);
    pauseModifier = new PauseModifier(this);
    plantModifier = new PlantModifier(this);
    columnPlantModifier = new ColumnPlantModifier(this);
    levelModifier = new LevelModifier(this);
    zenGardenModifier = new ZenGardenModifier(this);
    gameHandleManager = new GameHandleManager(this);

    // 绑定按钮点击事件
    connect(ui->mod_sunlight_btn, &QPushButton::clicked, this, &MainWindow::onModSunlightClicked);
    connect(ui->mod_coin_btn, &QPushButton::clicked, this, &MainWindow::onModCoinClicked);
    connect(ui->cd_btn, &QPushButton::clicked, this, &MainWindow::onCdClicked);
    connect(ui->no_cd_btn, &QPushButton::clicked, this, &MainWindow::onNoCdClicked);
    connect(ui->handle_find_btn, &QPushButton::clicked, this, &MainWindow::initGameHandle);
    connect(ui->mod_pause_checkbox, &QCheckBox::clicked, this, &MainWindow::modPause);
    connect(ui->mod_plant_decr_life_checkbox, &QCheckBox::clicked, this, &MainWindow::modifyPlantDecrLife);
    connect(ui->mod_column_plant_checkbox, &QCheckBox::clicked, this, &MainWindow::modColumnPlant);
    connect(ui->pass_level_btn, &QPushButton::clicked, this, &MainWindow::onPassLevelClicked);
    connect(ui->water_all_btn, &QPushButton::clicked, this, &MainWindow::onWaterAllClicked);
    connect(ui->fertilize_all_btn, &QPushButton::clicked, this, &MainWindow::onFertilizeAllClicked);
    connect(ui->fulfill_needs_btn, &QPushButton::clicked, this, &MainWindow::onFulfillNeedsClicked);

    // 菜单栏入口同时显示 GitHub 图标和完整仓库地址，点击直接打开本项目页面。
    QToolButton *projectButton = new QToolButton(ui->menubar);
    projectButton->setObjectName(QStringLiteral("projectAddressButton"));
    projectButton->setIcon(QIcon(QStringLiteral(":/assets/github.png")));
    projectButton->setIconSize(QSize(18, 18));
    projectButton->setText(QStringLiteral("https://github.com/superjunjie/PVZ_Cheating"));
    projectButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    projectButton->setAutoRaise(true);
    projectButton->setCursor(Qt::PointingHandCursor);
    ui->menubar->setCornerWidget(projectButton, Qt::TopLeftCorner);
    projectButton->show();
    // 保持与原来菜单栏一致的高度，避免窗口整体变矮。
    ui->menubar->setMinimumHeight(ui->menubar->sizeHint().height() + 8);
    connect(projectButton, &QToolButton::clicked, this, []() {
        QDesktopServices::openUrl(QUrl(QStringLiteral("https://github.com/superjunjie/PVZ_Cheating")));
    });

    setCooldownActive(false);

    // 绑定信号
    connect(this, &MainWindow::showMessageSignal, this, &MainWindow::showMessage, Qt::QueuedConnection);
}

MainWindow::~MainWindow()
{
    delete sunlightModifier;
    delete coinModifier;
    delete cooldownModifier;
    delete pauseModifier;
    delete plantModifier;
    delete columnPlantModifier;
    delete levelModifier;
    delete zenGardenModifier;
    delete gameHandleManager;
    delete ui;
}

// 修改阳光
void MainWindow::onModSunlightClicked()
{
    int sunlightValue = ui->mod_sunlight_input->value();
    bool autoMod = ui->mod_sunlight_auto_checkbox->isChecked();
    sunlightModifier->modify(sunlightValue, autoMod);
}

// 修改金币
void MainWindow::onModCoinClicked()
{
    int coinValue = ui->mod_coin_input->value();
    coinModifier->modify(coinValue);
}

// 关闭无冷却
void MainWindow::onCdClicked()
{
    cooldownModifier->disable();
    setCooldownActive(false);
}

// 开启无冷却
void MainWindow::onNoCdClicked()
{
    cooldownModifier->enable();
    setCooldownActive(true);
}

// 无冷却开启时更新按钮文字和高亮状态
void MainWindow::setCooldownActive(bool active)
{
    cooldownActive = active;
    QPushButton *button = ui->no_cd_btn;
    if (active) {
        button->setText("无冷却（已开启）");
        button->setStyleSheet("QPushButton { border: 2px solid #2e8b57; border-radius: 3px; color: #1b6e43; font-weight: bold; background-color: transparent; }");
    } else {
        button->setText("无冷却");
        button->setStyleSheet(QString());
    }
    ui->cd_btn->setEnabled(active);
}

// 取消暂停窗口
void MainWindow::modPause()
{
    bool enable = ui->mod_pause_checkbox->isChecked();
    pauseModifier->togglePause(enable);
}

// 植物无敌
void MainWindow::modifyPlantDecrLife()
{
    bool enable = ui->mod_plant_decr_life_checkbox->isChecked();
    plantModifier->plantDecrLifeModify(enable);
}

// 排山倒海：一次种下一列植物
void MainWindow::modColumnPlant()
{
    bool enable = ui->mod_column_plant_checkbox->isChecked();
    if (!columnPlantModifier->setEnabled(enable)) {
        // 写入失败时恢复勾选状态，使其与游戏内存中的实际状态一致。
        ui->mod_column_plant_checkbox->setChecked(!enable);
    }
}

// 一键通关
void MainWindow::onPassLevelClicked()
{
    levelModifier->passLevel();
}

// 禅境花园一键浇水
void MainWindow::onWaterAllClicked()
{
    zenGardenModifier->waterAll();
}

// 禅境花园一键施肥
void MainWindow::onFertilizeAllClicked()
{
    zenGardenModifier->fertilizeAll();
}

// 禅境花园一键满足需求
void MainWindow::onFulfillNeedsClicked()
{
    zenGardenModifier->fulfillAllNeeds();
}

void MainWindow::showMessage(const QString& message)
{
    QMessageBox::information(this, "Info", message);
}

// 初始化游戏句柄
void MainWindow::initGameHandle()
{
    gameHandleManager->initGameHandle();
}

// 初始化控件状态
void MainWindow::reloadButtonsState(bool state)
{
    gameHandleManager->reloadButtonsState(state);
}
