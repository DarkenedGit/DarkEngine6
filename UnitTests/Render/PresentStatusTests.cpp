#include <gtest/gtest.h>

#include "Render/PresentStatus.h"

#include <dxgi.h>

using Dark::PresentStatus;
using Dark::classifyPresent;

TEST(PresentStatus, SuccessIsOk)
{
    EXPECT_EQ(classifyPresent(S_OK, S_OK), PresentStatus::Ok);
    EXPECT_EQ(classifyPresent(DXGI_STATUS_OCCLUDED, S_OK), PresentStatus::Ok);
}

TEST(PresentStatus, FailureWithoutRemovalStaysFailed)
{
    EXPECT_EQ(classifyPresent(E_FAIL, S_OK), PresentStatus::Failed);
    EXPECT_EQ(classifyPresent(DXGI_ERROR_INVALID_CALL, S_OK), PresentStatus::Failed);
}

TEST(PresentStatus, RemovedHungAndResetAreDeviceRemoved)
{
    EXPECT_EQ(classifyPresent(DXGI_ERROR_DEVICE_REMOVED, S_OK), PresentStatus::DeviceRemoved);
    EXPECT_EQ(classifyPresent(E_FAIL, DXGI_ERROR_DEVICE_REMOVED), PresentStatus::DeviceRemoved);
    EXPECT_EQ(classifyPresent(E_FAIL, DXGI_ERROR_DEVICE_HUNG), PresentStatus::DeviceRemoved);
    EXPECT_EQ(classifyPresent(E_FAIL, DXGI_ERROR_DEVICE_RESET), PresentStatus::DeviceRemoved);
    EXPECT_EQ(classifyPresent(DXGI_ERROR_DEVICE_HUNG, DXGI_ERROR_DEVICE_HUNG), PresentStatus::DeviceRemoved);
    EXPECT_EQ(classifyPresent(DXGI_ERROR_DEVICE_RESET, DXGI_ERROR_DEVICE_RESET), PresentStatus::DeviceRemoved);
}
