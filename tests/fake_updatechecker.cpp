#include "ui/UpdateChecker.h"

// Test double: the real checker queries api.github.com. Tests stay offline.
namespace NZXTKrakenPump {

UpdateChecker::UpdateChecker(QObject* parent) : QObject(parent) {}
void UpdateChecker::check(const QString&) {}

} // namespace NZXTKrakenPump
