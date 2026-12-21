#include "modifiers.h"
#include "mainwindow.h"
#include "ui_mainwindow.h"
#include <cstring>
#include <vector>

namespace {
bool readGameMemory(HANDLE process, DWORD address, void* buffer, SIZE_T size)
{
    SIZE_T bytesRead = 0;
    LPCVOID remoteAddress = reinterpret_cast<LPCVOID>(static_cast<uintptr_t>(address));
    return ReadProcessMemory(process, remoteAddress, buffer, size, &bytesRead) != FALSE
           && bytesRead == size;
}

bool writeGameMemory(HANDLE process, DWORD address, const void* buffer, SIZE_T size, DWORD* errorCode = nullptr)
{
    LPVOID remoteAddress = reinterpret_cast<LPVOID>(static_cast<uintptr_t>(address));
    DWORD oldProtect = 0;
    if (!VirtualProtectEx(process, remoteAddress, size, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        if (errorCode != nullptr) {
            *errorCode = GetLastError();
        }
        return false;
    }

    SIZE_T bytesWritten = 0;
    const BOOL writeOk = WriteProcessMemory(process, remoteAddress, buffer, size, &bytesWritten);
    const DWORD writeError = writeOk ? ERROR_SUCCESS : GetLastError();

    DWORD ignoredProtect = 0;
    VirtualProtectEx(process, remoteAddress, size, oldProtect, &ignoredProtect);

    if (!writeOk || bytesWritten != size) {
        if (errorCode != nullptr) {
            *errorCode = writeOk ? ERROR_BAD_LENGTH : writeError;
        }
        return false;
    }
    return true;
}

void appendDword(std::vector<BYTE>& code, DWORD value)
{
    for (int i = 0; i < 4; ++i) {
        code.push_back(static_cast<BYTE>((value >> (i * 8)) & 0xFF));
    }
}

// 在 32 位游戏进程里调用 Board::FadeOutLevel() 的 x86 机器码。
// C++ 调用约定（MSVC thiscall）：ECX = Board*，调用后恢复寄存器并返回。
std::vector<BYTE> buildPassLevelShellcode()
{
    std::vector<BYTE> code;
    code.push_back(0x60);                                  // pushad
    code.push_back(0xBB); appendDword(code, LAWN_APP_BASE); // mov ebx, LAWN_APP_BASE
    code.push_back(0x8B); code.push_back(0x0B);            // mov ecx, [ebx]
    code.push_back(0x8B); code.push_back(0x89);
    appendDword(code, BOARD_PTR_OFFSET);                   // mov ecx, [ecx + BOARD_PTR_OFFSET]
    code.push_back(0xBB);
    appendDword(code, LEVEL_PASS_FUNCTION_ADDRESS);        // mov ebx, LEVEL_PASS_FUNCTION_ADDRESS
    code.push_back(0xFF); code.push_back(0xD3);            // call ebx
    code.push_back(0x61);                                  // popad
    code.push_back(0xC3);                                  // ret
    return code;
}
}

void SunlightModifier::modify(int sunlightValue, bool autoMod)
{
    if (autoMod) {
        if (!this->tSunlightRunning) {
            // 开启线程定时修改阳光
            this->tSunlightRunning = true;
            std::thread(&SunlightModifier::autoModify, this, sunlightValue).detach();
        }
    } else {
        this->tSunlightRunning = false;
        if (writeMemo(mainWindow->gameHandle,SUNLIGHT_BASE, SUNLIGHT_OFFSET1, SUNLIGHT_OFFSET2, sunlightValue)) {
            QMessageBox::information(mainWindow, "Info", "修改阳光数量成功");
        } else {
            QMessageBox::warning(mainWindow, "Warning", "修改阳光数量失败");
        }
    }
}

void SunlightModifier::autoModify(int sunlightValue)
{
    emit mainWindow->showMessageSignal("开启定时修改阳光");
    while (this->tSunlightRunning) {
        if (!writeMemo(mainWindow->gameHandle,SUNLIGHT_BASE, SUNLIGHT_OFFSET1, SUNLIGHT_OFFSET2, sunlightValue)) {
            break;
        }
        Sleep(3000); // 每隔三秒执行一次
    }
}

void CoinModifier::modify(int coinValue)
{
    bool res = true;
    res = res && writeMemo(mainWindow->gameHandle,COIN_BASE, COIN_OFFSET1, COIN_OFFSET2, coinValue);
    res = res && writeMemo(mainWindow->gameHandle,GCOIN_BASE, GCOIN_OFFSET1, GCOIN_OFFSET2, coinValue);
    res = res && writeMemo(mainWindow->gameHandle,DIAMOND_BASE, DIAMOND_OFFSET1, DIAMOND_OFFSET2, coinValue);

    if (res) {
        QMessageBox::information(mainWindow, "Info", "修改货币数量成功");
    } else {
        QMessageBox::warning(mainWindow, "Warning", "修改货币数量失败");
    }
}

void CooldownModifier::enable()
{
    if (!this->tCDRunning) {
        // 开启线程不间断修改冷却
        this->tCDRunning = true;
        std::thread(&CooldownModifier::modify, this).detach();
    }
}

void CooldownModifier::disable()
{
    this->tCDRunning = false;
}

void CooldownModifier::modify()
{
    emit mainWindow->showMessageSignal("开启无冷却");
    while (this->tCDRunning) {
        DWORD Final_Address = Readmeo(mainWindow->gameHandle, CD_BASE, CD_OFFSET1, CD_OFFSET2);
        ReadProcessMemory(mainWindow->gameHandle, (LPVOID)(Final_Address), &Final_Address, 4, 0);
        int value = 1;
        for (int i = 0; i < 14; i++) {
            WriteProcessMemory(mainWindow->gameHandle, (LPVOID)(Final_Address + 0x70 + (0x50) * i), &value, sizeof(DWORD), 0);
        }
        Sleep(500);
    }
}

void PauseModifier::togglePause(bool enable)
{
    LPVOID address = reinterpret_cast<LPVOID>(PAUSE_ADDRESS);
    SIZE_T size = PAUSE_SIZE;
    BYTE* destInstuctionArray;

    // 初始化指令数组
    if (this->pauseInstructionArray == nullptr) {
        this->pauseInstructionArray = new BYTE[size];
        SIZE_T bytesRead;
        if (!ReadProcessMemory(mainWindow->gameHandle, address, this->pauseInstructionArray, size, &bytesRead)) {
            QMessageBox::information(mainWindow, "Info", "读取内存指令失败");
            return;
        }
    }

    if (this->nopArray == nullptr) {
        this->nopArray = new BYTE[size];
        memset(this->nopArray, NOP, size);
    }

    // 切换目标指令数组
    if (enable) {
        destInstuctionArray = this->nopArray;
    } else {
        destInstuctionArray = this->pauseInstructionArray;
    }

    DWORD oldProtect;
    if (!VirtualProtectEx(mainWindow->gameHandle, address, size, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        QMessageBox::warning(mainWindow, "Warning", "取消内存保护出错");
        return;
    }

    SIZE_T bytesWritten;
    if (!WriteProcessMemory(mainWindow->gameHandle, address, destInstuctionArray, size, &bytesWritten)) {
        QMessageBox::warning(mainWindow, "Warning", "写入内存出错");
        return;
    }

    if (!VirtualProtectEx(mainWindow->gameHandle, address, size, oldProtect, &oldProtect)) {
        QMessageBox::warning(mainWindow, "Warning", "恢复内存保护出错");
        return;
    }
}

PauseModifier::~PauseModifier(){
    if(this->pauseInstructionArray != nullptr){
        delete[] this->pauseInstructionArray;
    }
    if(this->nopArray != nullptr){
        delete[] this->nopArray;
    }
}

bool ColumnPlantModifier::setEnabled(bool enable)
{
    HANDLE hProcess = mainWindow->gameHandle;
    if (hProcess == nullptr) {
        QMessageBox::warning(mainWindow, "Warning", "请先点击“寻找游戏进程”，确认已连接游戏。");
        return false;
    }

    BYTE currentBytes[COLUMN_PLANT_SIZE] = {};
    if (!readGameMemory(hProcess, COLUMN_PLANT_ADDRESS, currentBytes, sizeof(currentBytes))) {
        QMessageBox::warning(mainWindow, "Warning", "读取排山倒海功能的内存失败，请重新点击“寻找游戏进程”。");
        return false;
    }

    const bool isOriginal = memcmp(currentBytes, COLUMN_PLANT_ORIGINAL, sizeof(currentBytes)) == 0;
    const bool isPatched = memcmp(currentBytes, COLUMN_PLANT_NOP, sizeof(currentBytes)) == 0;
    if (!isOriginal && !isPatched) {
        QMessageBox::warning(mainWindow, "Warning",
                             "当前游戏版本与排山倒海功能不匹配，已取消操作。\n"
                             "本功能适用于植物大战僵尸杂交版 v2.1 / v3.19。");
        return false;
    }

    if (enable) {
        if (isPatched) {
            this->enabled = true;
            return true;
        }
        DWORD errorCode = ERROR_SUCCESS;
        if (!writeGameMemory(hProcess, COLUMN_PLANT_ADDRESS, COLUMN_PLANT_NOP,
                             sizeof(COLUMN_PLANT_NOP), &errorCode)) {
            QMessageBox::warning(mainWindow, "Warning",
                                 QString("开启排山倒海失败：写入内存出错（错误码 %1）。").arg(errorCode));
            return false;
        }
        this->enabled = true;
        return true;
    }

    if (isOriginal) {
        this->enabled = false;
        return true;
    }
    DWORD errorCode = ERROR_SUCCESS;
    if (!writeGameMemory(hProcess, COLUMN_PLANT_ADDRESS, COLUMN_PLANT_ORIGINAL,
                         sizeof(COLUMN_PLANT_ORIGINAL), &errorCode)) {
        QMessageBox::warning(mainWindow, "Warning",
                             QString("关闭排山倒海失败：恢复内存出错（错误码 %1）。").arg(errorCode));
        return false;
    }
    this->enabled = false;
    return true;
}

ColumnPlantModifier::~ColumnPlantModifier()
{
    if (!this->enabled || mainWindow == nullptr || mainWindow->gameHandle == nullptr) {
        return;
    }
    BYTE currentBytes[COLUMN_PLANT_SIZE] = {};
    if (readGameMemory(mainWindow->gameHandle, COLUMN_PLANT_ADDRESS, currentBytes, sizeof(currentBytes))
        && memcmp(currentBytes, COLUMN_PLANT_NOP, sizeof(currentBytes)) == 0) {
        writeGameMemory(mainWindow->gameHandle, COLUMN_PLANT_ADDRESS, COLUMN_PLANT_ORIGINAL,
                        sizeof(COLUMN_PLANT_ORIGINAL));
    }
}

void LevelModifier::passLevel()
{
    HANDLE hProcess = mainWindow->gameHandle;
    if (hProcess == nullptr) {
        QMessageBox::warning(mainWindow, "Warning", "请先点击“寻找游戏进程”，确认已连接游戏。");
        return;
    }

    DWORD lawnApp = 0;
    if (!readGameMemory(hProcess, LAWN_APP_BASE, &lawnApp, sizeof(lawnApp)) || lawnApp == 0) {
        QMessageBox::warning(mainWindow, "Warning", "读取游戏数据失败，请重新点击“寻找游戏进程”。");
        return;
    }

    DWORD board = 0;
    if (!readGameMemory(hProcess, lawnApp + BOARD_PTR_OFFSET, &board, sizeof(board)) || board == 0) {
        QMessageBox::warning(mainWindow, "Warning", "当前不在关卡中，请先进入关卡并开始战斗后再使用一键通关。");
        return;
    }

    DWORD gameScene = 0;
    if (!readGameMemory(hProcess, lawnApp + GAME_SCENE_OFFSET, &gameScene, sizeof(gameScene))) {
        QMessageBox::warning(mainWindow, "Warning", "读取游戏场景失败，请重新点击“寻找游戏进程”。");
        return;
    }
    if (gameScene != GAME_SCENE_PLAYING) {
        QMessageBox::warning(mainWindow, "Warning", "当前不在战斗关卡中，请先进入关卡并开始战斗后再使用一键通关。");
        return;
    }

    DWORD fadeOutCounter = 0;
    if (!readGameMemory(hProcess, board + BOARD_FADE_OUT_COUNTER_OFFSET, &fadeOutCounter, sizeof(fadeOutCounter))) {
        QMessageBox::warning(mainWindow, "Warning", "读取关卡状态失败，请重新点击“寻找游戏进程”。");
        return;
    }
    if (fadeOutCounter > 0) {
        // 已经在结算中，视为成功，不再弹窗打扰。
        return;
    }

    // 先用特征码确认目标游戏的过关函数与预期一致，避免版本不匹配时调用错误地址。
    BYTE signature[sizeof(LEVEL_PASS_SIGNATURE)] = {};
    if (!readGameMemory(hProcess,
                        LEVEL_PASS_FUNCTION_ADDRESS + LEVEL_PASS_SIGNATURE_OFFSET,
                        signature,
                        sizeof(signature))
        || memcmp(signature, LEVEL_PASS_SIGNATURE, sizeof(signature)) != 0) {
        QMessageBox::warning(mainWindow, "Warning",
                             "当前游戏版本与一键通关功能不匹配，已取消操作。\n"
                             "本功能适用于植物大战僵尸杂交版 v2.1 / v3.19。");
        return;
    }

    const std::vector<BYTE> shellcode = buildPassLevelShellcode();
    LPVOID remoteCode = VirtualAllocEx(hProcess, nullptr, shellcode.size(),
                                       MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (remoteCode == nullptr) {
        QMessageBox::warning(mainWindow, "Warning",
                             QString("一键通关失败：无法在游戏进程中分配内存（错误码 %1）。").arg(GetLastError()));
        return;
    }

    if (!WriteProcessMemory(hProcess, remoteCode, shellcode.data(), shellcode.size(), nullptr)) {
        const DWORD errorCode = GetLastError();
        VirtualFreeEx(hProcess, remoteCode, 0, MEM_RELEASE);
        QMessageBox::warning(mainWindow, "Warning",
                             QString("一键通关失败：写入调用代码出错（错误码 %1）。").arg(errorCode));
        return;
    }

    // 通过远程线程在游戏进程内执行过关函数，与游戏自身的过关按钮走同一套结算逻辑。
    HANDLE hThread = CreateRemoteThread(hProcess, nullptr, 0,
                                        reinterpret_cast<LPTHREAD_START_ROUTINE>(remoteCode),
                                        nullptr, 0, nullptr);
    if (hThread == nullptr) {
        const DWORD errorCode = GetLastError();
        VirtualFreeEx(hProcess, remoteCode, 0, MEM_RELEASE);
        QMessageBox::warning(mainWindow, "Warning",
                             QString("一键通关失败：无法创建远程线程（错误码 %1）。").arg(errorCode));
        return;
    }

    const DWORD waitResult = WaitForSingleObject(hThread, 3000);
    CloseHandle(hThread);
    if (waitResult != WAIT_OBJECT_0) {
        // 线程可能仍在执行，此时不能释放它正在运行的代码内存。
        QMessageBox::warning(mainWindow, "Warning",
                             "一键通关调用超时，请查看游戏画面是否已开始过关。");
        return;
    }
    VirtualFreeEx(hProcess, remoteCode, 0, MEM_RELEASE);

    // 调用成功：保持安静，由游戏自己播放过关结算，不再弹出提示框。
    Sleep(100);
}

void GameHandleManager::initGameHandle()
{
    // 去掉输入框首尾的空格，避免默认窗口名末尾的空格导致 FindWindow 完全匹配失败。
    QString windowName = mainWindow->ui->window_name_input->text().trimmed();
    DWORD errorCode = ERROR_SUCCESS;
    HANDLE hgame = getGameHandle(nullptr, reinterpret_cast<LPCWSTR>(windowName.toStdWString().c_str()), &errorCode);
    bool reloadState = false;
    if (hgame == nullptr) {
        if (errorCode == ERROR_FILE_NOT_FOUND) {
            QMessageBox::warning(mainWindow, "Warning",
                                 QString("未找到标题为“%1”的游戏窗口。\n"
                                         "请确认输入的窗口名与游戏标题栏完全一致（包括空格和版本号），"
                                         "并确认游戏已经打开。").arg(windowName));
        } else {
            QMessageBox::warning(mainWindow, "Warning",
                                 QString("已找到游戏窗口，但无法访问游戏进程（错误码 %1）。\n"
                                         "请右键选择“以管理员身份运行”本修改器后再试；"
                                         "如果仍然失败，请确认修改器与游戏的运行权限一致。").arg(errorCode));
        }
    } else {
        QString handleStr = QString("%1").arg(reinterpret_cast<quintptr>(hgame), sizeof(void*) * 2, 16, QChar('0'));
        QMessageBox::information(mainWindow, "Information", QString("句柄ID：%1").arg(handleStr));
        mainWindow->gameHandle = hgame;
        reloadState = true;
    }
    reloadButtonsState(reloadState);
}

void GameHandleManager::reloadButtonsState(bool reloadState)
{
    if (this->handleInited == reloadState) {
        return;
    }
    this->handleInited = reloadState;
    mainWindow->ui->no_cd_btn->setEnabled(this->handleInited);
    mainWindow->ui->cd_btn->setEnabled(this->handleInited && mainWindow->cooldownActive);
    mainWindow->ui->mod_sunlight_input->setEnabled(this->handleInited);
    mainWindow->ui->mod_sunlight_btn->setEnabled(this->handleInited);
    mainWindow->ui->mod_sunlight_auto_checkbox->setEnabled(this->handleInited);
    mainWindow->ui->mod_pause_checkbox->setEnabled(this->handleInited);
    mainWindow->ui->mod_coin_input->setEnabled(this->handleInited);
    mainWindow->ui->mod_coin_btn->setEnabled(this->handleInited);
    mainWindow->ui->mod_plant_decr_life_checkbox->setEnabled(this->handleInited);
    mainWindow->ui->mod_column_plant_checkbox->setEnabled(this->handleInited);
    mainWindow->ui->pass_level_btn->setEnabled(this->handleInited);
}

void PlantModifier::plantDecrLifeModify(bool enable)
{
    LPVOID address = reinterpret_cast<LPVOID>(PLANT_DECR_LIFE_ADDRESS);
    SIZE_T size = PLANT_DECR_LIFE_SIZE;
    BYTE* destInstuctionArray;

    // 初始化指令数组
    if (this->plantDecrLifeInstructionArray == nullptr) {
        this->plantDecrLifeInstructionArray = new BYTE[size];
        SIZE_T bytesRead;
        if (!ReadProcessMemory(mainWindow->gameHandle, address, this->plantDecrLifeInstructionArray, size, &bytesRead)) {
            QMessageBox::information(mainWindow, "Info", "读取内存指令失败");
            return;
        }
    }

    if (this->nopArray == nullptr) {
        this->nopArray = new BYTE[size];
        memset(this->nopArray, NOP, size);
    }

    // 切换目标指令数组
    if (enable) {
        destInstuctionArray = this->nopArray;
    } else {
        destInstuctionArray = this->plantDecrLifeInstructionArray;
    }

    DWORD oldProtect;
    if (!VirtualProtectEx(mainWindow->gameHandle, address, size, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        QMessageBox::warning(mainWindow, "Warning", "取消内存保护出错");
        return;
    }

    SIZE_T bytesWritten;
    if (!WriteProcessMemory(mainWindow->gameHandle, address, destInstuctionArray, size, &bytesWritten)) {
        QMessageBox::warning(mainWindow, "Warning", "写入内存出错");
        return;
    }

    if (!VirtualProtectEx(mainWindow->gameHandle, address, size, oldProtect, &oldProtect)) {
        QMessageBox::warning(mainWindow, "Warning", "恢复内存保护出错");
        return;
    }
}

PlantModifier::~PlantModifier(){
    if(this->plantDecrLifeInstructionArray != nullptr){
        delete[] this->plantDecrLifeInstructionArray;
    }
    if(this->nopArray != nullptr){
        delete[] this->nopArray;
    }
}
