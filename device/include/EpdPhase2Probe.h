#pragma once

#include <Arduino.h>
#include <stdint.h>

class EpdPhase2Probe {
public:
    static EpdPhase2Probe& getInstance();

    // 探针套 1：[阶段二核心] 3-wire SPI 读芯片 ID/状态/温度 + 0x00(PSR) 外部 LUT 切换位与 1.2s 黑白 LUT 探测
    void runSpiAndPsrProbeSuite();

    // 探针套 2：[阶段二扩展] 0x12(DRF) 刷新参数字节 + 隐藏局部刷新指令 0x83(PTLW) / 0x90-0x92(PTL) 探测
    void runDrfAndPartialProbeSuite();

private:
    EpdPhase2Probe() = default;
    ~EpdPhase2Probe() = default;
    EpdPhase2Probe(const EpdPhase2Probe&) = delete;
    EpdPhase2Probe& operator=(const EpdPhase2Probe&) = delete;
};
