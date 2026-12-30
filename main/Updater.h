#pragma once
#include <string>

namespace Updater {
void Setup();
void Loop();
void ConnectToWifi(bool updating);
bool SendOnline();
bool SendDiscovery();
bool Command(std::string& command, std::string& pay);
void MarkOtaSuccess();
void CheckBootRollback();
void ConfirmBootGood();
bool isBootConfirmed();
bool hasNvsError();
}  // namespace Updater
