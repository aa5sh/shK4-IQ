#include "ui/Notifier.h"

struct Notifier::Private {};
Notifier::Notifier(QObject *parent) : QObject(parent) {}
Notifier::~Notifier() = default;
void Notifier::requestPermission() {}
void Notifier::show(const QString &, const QString &, const QString &, qint64, bool) {}
