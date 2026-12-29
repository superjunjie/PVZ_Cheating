#ifndef MODIFIERS_H
#define MODIFIERS_H

#include <QMainWindow>
#include <QMessageBox>
#include <QSettings>
#include <thread>
#include <Windows.h>
#include "constants.h"
#include "utils.h"

class MainWindow;

class Modifier
{
public:
    explicit Modifier(MainWindow* mainWindow) : mainWindow(mainWindow) {}
    virtual ~Modifier() {}

protected:
    MainWindow* mainWindow;
};

// 阳光修改器
class SunlightModifier : public Modifier
{
public:
    using Modifier::Modifier;
    void modify(int sunlightValue, bool autoMod);
    void autoModify(int sunlightValue);
private:
    bool tSunlightRunning = false;
};

// 银币修改器
class CoinModifier : public Modifier
{
public:
    using Modifier::Modifier;
    void modify(int coinValue);
};

// 冷却修改器
class CooldownModifier : public Modifier
{
public:
    using Modifier::Modifier;
    void enable();
    void disable();
    void modify();
private:
    bool tCDRunning = false;
};

// 暂停框修改器
class PauseModifier : public Modifier
{
public:
    using Modifier::Modifier;
    ~PauseModifier();
    void togglePause(bool enable);
private:
    BYTE* pauseInstructionArray = nullptr;
    BYTE* nopArray = nullptr;
};

// 植物修改器
class PlantModifier : public Modifier
{
public:
    using Modifier::Modifier;
    ~PlantModifier();
    void plantDecrLifeModify(bool enable);
private:
    BYTE* plantDecrLifeInstructionArray = nullptr;
    BYTE* nopArray = nullptr;
};

// 排山倒海修改器：一次种下一列植物
class ColumnPlantModifier : public Modifier
{
public:
    using Modifier::Modifier;
    ~ColumnPlantModifier();
    bool setEnabled(bool enable);
private:
    bool enabled = false;
};

// 一键通关修改器
class LevelModifier : public Modifier
{
public:
    using Modifier::Modifier;
    void passLevel();
};

enum class ZenGardenAction
{
    Water,
    Fertilize,
    FulfillAll
};

// 禅境花园修改器：一键浇水 / 一键施肥 / 一键满足需求
class ZenGardenModifier : public Modifier
{
public:
    using Modifier::Modifier;
    void waterAll();
    void fertilizeAll();
    void fulfillAllNeeds();
private:
    void applyToAllPlants(ZenGardenAction action);
};

// 游戏上下文管理
class GameHandleManager : public Modifier
{
public:
    using Modifier::Modifier;
    void initGameHandle();
    void reloadButtonsState(bool state);
private:
    bool handleInited = false;
};

#endif // MODIFIERS_H
