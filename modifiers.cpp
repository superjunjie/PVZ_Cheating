#include "modifiers.h"
#include "mainwindow.h"
#include "ui_mainwindow.h"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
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

enum ZenGardenShellcodeLabel
{
    ZEN_GARDEN_LABEL_LOOP = 0,
    ZEN_GARDEN_LABEL_NEXT,
    ZEN_GARDEN_LABEL_END,
    ZEN_GARDEN_LABEL_DO_WATER,
    ZEN_GARDEN_LABEL_DO_FERTILIZE,
    ZEN_GARDEN_LABEL_DO_FULFILL,
    ZEN_GARDEN_LABEL_AFTER_ACTION,
    ZEN_GARDEN_LABEL_COUNT
};

// 生成 32 位 x86 机器码的小工具，支持带标签的短跳转/长跳转。
class X86ShellcodeBuilder
{
public:
    explicit X86ShellcodeBuilder(DWORD baseAddress) : baseAddress(baseAddress) {}

    void emitByte(BYTE value)
    {
        code.push_back(value);
    }

    void emitBytes(std::initializer_list<BYTE> values)
    {
        code.insert(code.end(), values.begin(), values.end());
    }

    void emitDword(DWORD value)
    {
        appendDword(code, value);
    }

    void emitCall(DWORD targetAddress)
    {
        emitByte(0xE8);
        const DWORD nextAddress = baseAddress + static_cast<DWORD>(code.size()) + 4;
        emitDword(targetAddress - nextAddress);
    }

    void emitJe(ZenGardenShellcodeLabel label)
    {
        emitBytes({ 0x0F, 0x84 });
        emitLabelReference(label);
    }

    void emitJne(ZenGardenShellcodeLabel label)
    {
        emitBytes({ 0x0F, 0x85 });
        emitLabelReference(label);
    }

    void emitJs(ZenGardenShellcodeLabel label)
    {
        emitBytes({ 0x0F, 0x88 });
        emitLabelReference(label);
    }

    void emitJae(ZenGardenShellcodeLabel label)
    {
        emitBytes({ 0x0F, 0x83 });
        emitLabelReference(label);
    }

    void emitJmp(ZenGardenShellcodeLabel label)
    {
        emitByte(0xE9);
        emitLabelReference(label);
    }

    void markLabel(ZenGardenShellcodeLabel label)
    {
        labelOffsets[label] = code.size();
        labelDefined[label] = true;
        for (size_t i = 0; i < pendingLabels.size();) {
            const PendingLabel& pending = pendingLabels[i];
            if (pending.label != label) {
                ++i;
                continue;
            }
            const int32_t relative = static_cast<int32_t>(labelOffsets[label])
                    - static_cast<int32_t>(pending.offset + 4);
            writeDwordAt(pending.offset, static_cast<DWORD>(relative));
            pendingLabels.erase(pendingLabels.begin() + static_cast<std::ptrdiff_t>(i));
        }
    }

    std::vector<BYTE> takeCode()
    {
        return code;
    }

private:
    struct PendingLabel
    {
        size_t offset;
        ZenGardenShellcodeLabel label;
    };

    void emitLabelReference(ZenGardenShellcodeLabel label)
    {
        const size_t offset = code.size();
        emitDword(0);
        if (labelDefined[label]) {
            const int32_t relative = static_cast<int32_t>(labelOffsets[label])
                    - static_cast<int32_t>(offset + 4);
            writeDwordAt(offset, static_cast<DWORD>(relative));
            return;
        }
        pendingLabels.push_back({ offset, label });
    }

    void writeDwordAt(size_t offset, DWORD value)
    {
        for (int i = 0; i < 4; ++i) {
            code[offset + i] = static_cast<BYTE>((value >> (i * 8)) & 0xFF);
        }
    }

    DWORD baseAddress;
    std::vector<BYTE> code;
    size_t labelOffsets[ZEN_GARDEN_LABEL_COUNT] = {};
    bool labelDefined[ZEN_GARDEN_LABEL_COUNT] = {};
    std::vector<PendingLabel> pendingLabels;
};

const SIZE_T ZEN_GARDEN_CODE_BUFFER_SIZE = 512;
const DWORD ZEN_GARDEN_CODE_COUNTER_OFFSET = 0x1F0; // 远程代码缓冲区末尾存放本次处理数量

// 遍历当前场景中的植物，对满足需求的盆栽调用游戏自身的照料逻辑。
// 需求类型由 ZenGarden::GetPlantsNeed 返回：1 浇水、2 施肥、3 杀虫、4 听音乐。
// 一键满足需求时，浇水/施肥分别调用 PlantWatered / PlantFertilized，
// 杀虫和听音乐调用 PlantFulfillNeed，与游戏内对应道具的行为一致。
std::vector<BYTE> buildZenGardenActionShellcode(DWORD codeBase, ZenGardenAction action, DWORD counterAddress)
{
    X86ShellcodeBuilder builder(codeBase);

    auto emitWaterCall = [&builder]() {
        builder.emitByte(0x53); // push ebx
        builder.emitBytes({ 0x8B, 0x3D });
        builder.emitDword(LAWN_APP_BASE); // mov edi, [LAWN_APP_BASE]
        builder.emitBytes({ 0x8B, 0xBF });
        builder.emitDword(ZEN_GARDEN_PTR_OFFSET); // mov edi, [edi + 0x81C]
        builder.emitBytes({ 0x89, 0xF9 }); // mov ecx, edi
        builder.emitCall(ZEN_GARDEN_PLANT_WATERED_ADDRESS);
    };

    auto emitFertilizeLikeCall = [&builder](DWORD targetAddress) {
        builder.emitBytes({ 0x89, 0xDE }); // mov esi, ebx
        builder.emitBytes({ 0x8B, 0x3D });
        builder.emitDword(LAWN_APP_BASE); // mov edi, [LAWN_APP_BASE]
        builder.emitBytes({ 0x8B, 0xBF });
        builder.emitDword(ZEN_GARDEN_PTR_OFFSET); // mov edi, [edi + 0x81C]
        builder.emitByte(0x57); // push edi
        builder.emitCall(targetAddress);
    };

    auto emitCounterIncrement = [&builder, counterAddress]() {
        builder.emitBytes({ 0xFF, 0x05 });
        builder.emitDword(counterAddress); // inc dword ptr [counterAddress]
    };

    builder.emitByte(0x60); // pushad
    builder.emitBytes({ 0x83, 0xEC, 0x04 }); // sub esp, 4
    builder.emitBytes({ 0x8D, 0x34, 0x24 }); // lea esi, [esp]
    builder.emitBytes({ 0xC7, 0x06, 0x00, 0x00, 0x00, 0x00 }); // mov dword ptr [esi], 0
    builder.emitBytes({ 0x8B, 0x15 });
    builder.emitDword(LAWN_APP_BASE); // mov edx, [LAWN_APP_BASE]
    builder.emitBytes({ 0x8B, 0x92 });
    builder.emitDword(BOARD_PTR_OFFSET); // mov edx, [edx + BOARD_PTR_OFFSET]

    builder.markLabel(ZEN_GARDEN_LABEL_LOOP);
    builder.emitCall(BOARD_ITERATE_PLANTS_ADDRESS);
    builder.emitBytes({ 0x84, 0xC0 }); // test al, al
    builder.emitJe(ZEN_GARDEN_LABEL_END);
    builder.emitBytes({ 0x8B, 0x1E }); // mov ebx, [esi]
    builder.emitByte(0x60); // pushad

    builder.emitBytes({ 0x81, 0x7B, static_cast<BYTE>(ZEN_GARDEN_PLANT_SEED_TYPE_OFFSET) });
    builder.emitDword(ZEN_GARDEN_SEED_FLOWERPOT); // cmp dword ptr [ebx + 0x24], SEED_FLOWERPOT
    builder.emitJe(ZEN_GARDEN_LABEL_NEXT);

    builder.emitBytes({ 0x8B, 0x83 });
    builder.emitDword(ZEN_GARDEN_PLANT_POTTED_INDEX_OFFSET); // mov eax, [ebx + 0x13C]
    builder.emitBytes({ 0x85, 0xC0 }); // test eax, eax
    builder.emitJs(ZEN_GARDEN_LABEL_NEXT); // 过滤普通关卡植物（mPottedPlantIndex == -1）
    builder.emitByte(0x3D);
    builder.emitDword(ZEN_GARDEN_MAX_POTTED_INDEX); // cmp eax, max
    builder.emitJae(ZEN_GARDEN_LABEL_NEXT);
    builder.emitBytes({ 0x8B, 0x0B }); // mov ecx, [ebx]
    builder.emitBytes({ 0x69, 0xC0 });
    builder.emitDword(ZEN_GARDEN_POTTED_PLANT_SIZE); // imul eax, eax, 0x58
    builder.emitBytes({ 0x8B, 0x91 });
    builder.emitDword(PLAYER_INFO_PTR_OFFSET); // mov edx, [ecx + 0x82C]
    builder.emitBytes({ 0x8D, 0xB4, 0x10 });
    builder.emitDword(ZEN_GARDEN_POTTED_PLANTS_OFFSET); // lea esi, [eax + edx + 0x30000]

    builder.emitCall(ZEN_GARDEN_GET_PLANTS_NEED_ADDRESS);

    if (action == ZenGardenAction::Water || action == ZenGardenAction::Fertilize) {
        builder.emitByte(0x3D);
        builder.emitDword(action == ZenGardenAction::Water
                          ? ZEN_GARDEN_PLANT_NEED_WATER
                          : ZEN_GARDEN_PLANT_NEED_FERTILIZER);
        builder.emitJne(ZEN_GARDEN_LABEL_NEXT);
        if (action == ZenGardenAction::Water) {
            emitWaterCall();
        } else {
            emitFertilizeLikeCall(ZEN_GARDEN_PLANT_FERTILIZED_ADDRESS);
        }
        emitCounterIncrement();
    } else {
        // 一键满足需求：按当前需求类型分派到对应的游戏处理逻辑。
        builder.emitByte(0x3D);
        builder.emitDword(ZEN_GARDEN_PLANT_NEED_WATER);
        builder.emitJe(ZEN_GARDEN_LABEL_DO_WATER);
        builder.emitByte(0x3D);
        builder.emitDword(ZEN_GARDEN_PLANT_NEED_FERTILIZER);
        builder.emitJe(ZEN_GARDEN_LABEL_DO_FERTILIZE);
        builder.emitByte(0x3D);
        builder.emitDword(ZEN_GARDEN_PLANT_NEED_BUGSPRAY);
        builder.emitJe(ZEN_GARDEN_LABEL_DO_FULFILL);
        builder.emitByte(0x3D);
        builder.emitDword(ZEN_GARDEN_PLANT_NEED_PHONOGRAPH);
        builder.emitJne(ZEN_GARDEN_LABEL_NEXT);

        builder.markLabel(ZEN_GARDEN_LABEL_DO_FULFILL);
        emitFertilizeLikeCall(ZEN_GARDEN_PLANT_FULFILL_NEED_ADDRESS);
        builder.emitJmp(ZEN_GARDEN_LABEL_AFTER_ACTION);

        builder.markLabel(ZEN_GARDEN_LABEL_DO_WATER);
        emitWaterCall();
        builder.emitJmp(ZEN_GARDEN_LABEL_AFTER_ACTION);

        builder.markLabel(ZEN_GARDEN_LABEL_DO_FERTILIZE);
        emitFertilizeLikeCall(ZEN_GARDEN_PLANT_FERTILIZED_ADDRESS);

        builder.markLabel(ZEN_GARDEN_LABEL_AFTER_ACTION);
        emitCounterIncrement();
    }

    builder.markLabel(ZEN_GARDEN_LABEL_NEXT);
    builder.emitByte(0x61); // popad
    builder.emitJmp(ZEN_GARDEN_LABEL_LOOP);

    builder.markLabel(ZEN_GARDEN_LABEL_END);
    builder.emitBytes({ 0x83, 0xC4, 0x04 }); // add esp, 4
    builder.emitByte(0x61); // popad
    builder.emitByte(0xC3); // ret

    return builder.takeCode();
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

void ZenGardenModifier::waterAll()
{
    applyToAllPlants(ZenGardenAction::Water);
}

void ZenGardenModifier::fertilizeAll()
{
    applyToAllPlants(ZenGardenAction::Fertilize);
}

void ZenGardenModifier::fulfillAllNeeds()
{
    applyToAllPlants(ZenGardenAction::FulfillAll);
}

void ZenGardenModifier::applyToAllPlants(ZenGardenAction action)
{
    HANDLE hProcess = mainWindow->gameHandle;
    QString actionName;
    switch (action) {
    case ZenGardenAction::Water:
        actionName = "一键浇水";
        break;
    case ZenGardenAction::Fertilize:
        actionName = "一键施肥";
        break;
    case ZenGardenAction::FulfillAll:
        actionName = "一键满足需求";
        break;
    }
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
    DWORD zenGarden = 0;
    DWORD playerInfo = 0;
    if (!readGameMemory(hProcess, lawnApp + BOARD_PTR_OFFSET, &board, sizeof(board)) || board == 0
        || !readGameMemory(hProcess, lawnApp + ZEN_GARDEN_PTR_OFFSET, &zenGarden, sizeof(zenGarden)) || zenGarden == 0
        || !readGameMemory(hProcess, lawnApp + PLAYER_INFO_PTR_OFFSET, &playerInfo, sizeof(playerInfo)) || playerInfo == 0) {
        QMessageBox::warning(mainWindow, "Warning",
                             QString("当前不在禅境花园中，请先进入禅境花园后再使用“%1”。").arg(actionName));
        return;
    }

    LPVOID remoteCode = VirtualAllocEx(hProcess, nullptr, ZEN_GARDEN_CODE_BUFFER_SIZE,
                                       MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (remoteCode == nullptr) {
        QMessageBox::warning(mainWindow, "Warning",
                             QString("%1失败：无法在游戏进程中分配内存（错误码 %2）。")
                             .arg(actionName).arg(GetLastError()));
        return;
    }

    const DWORD codeAddress = static_cast<DWORD>(reinterpret_cast<uintptr_t>(remoteCode));
    const DWORD counterAddress = codeAddress + ZEN_GARDEN_CODE_COUNTER_OFFSET;
    const std::vector<BYTE> shellcode = buildZenGardenActionShellcode(codeAddress, action, counterAddress);
    if (shellcode.size() > ZEN_GARDEN_CODE_COUNTER_OFFSET) {
        VirtualFreeEx(hProcess, remoteCode, 0, MEM_RELEASE);
        QMessageBox::warning(mainWindow, "Warning", QString("%1失败：内部代码长度异常。").arg(actionName));
        return;
    }

    if (!WriteProcessMemory(hProcess, remoteCode, shellcode.data(), shellcode.size(), nullptr)) {
        const DWORD errorCode = GetLastError();
        VirtualFreeEx(hProcess, remoteCode, 0, MEM_RELEASE);
        QMessageBox::warning(mainWindow, "Warning",
                             QString("%1失败：写入调用代码出错（错误码 %2）。").arg(actionName).arg(errorCode));
        return;
    }

    // 先暂停游戏主循环，避免主线程在远程线程创建金币、植物或播放音效时并发更新/渲染。
    BYTE currentPauseByte = GAME_MAIN_LOOP_PATCH_ORIGINAL;
    if (!readGameMemory(hProcess, GAME_MAIN_LOOP_PATCH_ADDRESS, &currentPauseByte, sizeof(currentPauseByte))
        || currentPauseByte != GAME_MAIN_LOOP_PATCH_ORIGINAL) {
        VirtualFreeEx(hProcess, remoteCode, 0, MEM_RELEASE);
        QMessageBox::warning(mainWindow, "Warning",
                             "当前游戏版本与禅境花园功能不匹配，已取消操作。\n"
                             "本功能适用于植物大战僵尸杂交版 v2.1 / v3.19。");
        return;
    }

    const BYTE pausedByte = GAME_MAIN_LOOP_PATCH_PAUSED;
    DWORD pauseErrorCode = ERROR_SUCCESS;
    if (!writeGameMemory(hProcess, GAME_MAIN_LOOP_PATCH_ADDRESS, &pausedByte, sizeof(pausedByte), &pauseErrorCode)) {
        VirtualFreeEx(hProcess, remoteCode, 0, MEM_RELEASE);
        QMessageBox::warning(mainWindow, "Warning",
                             QString("%1失败：暂停游戏主线程出错（错误码 %2）。").arg(actionName).arg(pauseErrorCode));
        return;
    }

    // 给游戏主线程一点时间进入暂停循环，再执行远程代码。
    Sleep(50);

    HANDLE hThread = CreateRemoteThread(hProcess, nullptr, 0,
                                        reinterpret_cast<LPTHREAD_START_ROUTINE>(remoteCode),
                                        nullptr, 0, nullptr);
    if (hThread == nullptr) {
        const DWORD errorCode = GetLastError();
        const BYTE restoreByte = GAME_MAIN_LOOP_PATCH_ORIGINAL;
        writeGameMemory(hProcess, GAME_MAIN_LOOP_PATCH_ADDRESS, &restoreByte, sizeof(restoreByte));
        VirtualFreeEx(hProcess, remoteCode, 0, MEM_RELEASE);
        QMessageBox::warning(mainWindow, "Warning",
                             QString("%1失败：无法创建远程线程（错误码 %2）。").arg(actionName).arg(errorCode));
        return;
    }

    const DWORD waitResult = WaitForSingleObject(hThread, 5000);
    CloseHandle(hThread);

    // 无论远程线程是否完成，都必须先恢复主循环，否则游戏界面会一直卡住。
    const BYTE restoreByte = GAME_MAIN_LOOP_PATCH_ORIGINAL;
    const bool restored = writeGameMemory(hProcess, GAME_MAIN_LOOP_PATCH_ADDRESS,
                                          &restoreByte, sizeof(restoreByte));

    if (waitResult != WAIT_OBJECT_0) {
        // 线程可能仍在执行，此时不能释放它正在运行的代码内存。
        if (!restored) {
            QMessageBox::warning(mainWindow, "Warning",
                                 QString("%1调用超时，且恢复游戏主线程失败，请重启游戏。").arg(actionName));
        } else {
            QMessageBox::warning(mainWindow, "Warning",
                                 QString("%1调用超时，请查看游戏内植物状态。").arg(actionName));
        }
        return;
    }
    if (!restored) {
        VirtualFreeEx(hProcess, remoteCode, 0, MEM_RELEASE);
        QMessageBox::warning(mainWindow, "Warning",
                             QString("%1已完成，但恢复游戏主线程失败，请重启游戏。").arg(actionName));
        return;
    }

    DWORD handledCount = 0;
    const bool countRead = readGameMemory(hProcess, counterAddress, &handledCount, sizeof(handledCount));
    VirtualFreeEx(hProcess, remoteCode, 0, MEM_RELEASE);

    if (countRead && handledCount == 0) {
        QString message;
        switch (action) {
        case ZenGardenAction::Water:
            message = "当前没有需要浇水的植物（请确认已进入禅境花园）。";
            break;
        case ZenGardenAction::Fertilize:
            message = "当前没有需要施肥的植物（请确认已进入禅境花园）。";
            break;
        case ZenGardenAction::FulfillAll:
            message = "当前没有需要满足需求的植物（请确认已进入禅境花园）。";
            break;
        }
        QMessageBox::information(mainWindow, "Info", message);
    }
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
    mainWindow->ui->water_all_btn->setEnabled(this->handleInited);
    mainWindow->ui->fertilize_all_btn->setEnabled(this->handleInited);
    mainWindow->ui->fulfill_needs_btn->setEnabled(this->handleInited);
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
