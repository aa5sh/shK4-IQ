#include "ui/Notifier.h"
#import <UserNotifications/UserNotifications.h>
#include <QCoreApplication>
#include <QPointer>

static NSString *const kCategory = @"spot", *const kTune = @"tune", *const kHz = @"hz";

@interface SpotNotificationDelegate : NSObject <UNUserNotificationCenterDelegate>
@property(nonatomic, assign) QPointer<Notifier> owner;
@end

@implementation SpotNotificationDelegate
- (void)userNotificationCenter:(UNUserNotificationCenter *)center
    didReceiveNotificationResponse:(UNNotificationResponse *)response
             withCompletionHandler:(void (^)(void))done
{
    const bool tune = [response.actionIdentifier isEqualToString:kTune];
    const bool opened = [response.actionIdentifier isEqualToString:UNNotificationDefaultActionIdentifier];
    const qint64 hz = [response.notification.request.content.userInfo[kHz] longLongValue];
    // Not promised to arrive on the main thread.
    QMetaObject::invokeMethod(qApp, [owner = self.owner, tune, opened, hz] {
        if (!owner) return;
        if (tune) emit owner->tuneClicked(hz);
        else if (opened) emit owner->clicked();
    });
    done();
}
@end

struct Notifier::Private {
    UNUserNotificationCenter *center = nil;
    SpotNotificationDelegate *delegate = nil;       // which the center does not keep
};

Notifier::Notifier(QObject *parent) : QObject(parent), d(std::make_unique<Private>())
{
    if (!NSBundle.mainBundle.bundleIdentifier) return;      // the system throws for a bare program
    d->center = UNUserNotificationCenter.currentNotificationCenter;
    d->delegate = [SpotNotificationDelegate new];
    d->delegate.owner = this;
    d->center.delegate = d->delegate;
    UNNotificationAction *tune = [UNNotificationAction actionWithIdentifier:kTune title:tr("Tune there").toNSString()
                                                                    options:UNNotificationActionOptionNone];
    [d->center setNotificationCategories:[NSSet setWithObject:
        [UNNotificationCategory categoryWithIdentifier:kCategory actions:@[tune] intentIdentifiers:@[]
                                               options:UNNotificationCategoryOptionNone]]];
}

Notifier::~Notifier()
{
    if (d->center.delegate == d->delegate) d->center.delegate = nil;
}

void Notifier::requestPermission()
{
    [d->center requestAuthorizationWithOptions:UNAuthorizationOptionAlert | UNAuthorizationOptionSound
                             completionHandler:^(BOOL, NSError *error) {
                                 if (error) NSLog(@"Notifications: %@", error.localizedDescription);
                             }];
}

void Notifier::show(const QString &id, const QString &title, const QString &text, qint64 hz, bool sound)
{
    if (!d->center) return;
    UNMutableNotificationContent *c = [UNMutableNotificationContent new];
    c.title = title.toNSString();
    c.body = text.toNSString();
    c.categoryIdentifier = kCategory;
    c.userInfo = @{kHz : @(hz)};
    if (sound) c.sound = UNNotificationSound.defaultSound;
    [d->center addNotificationRequest:[UNNotificationRequest requestWithIdentifier:id.toNSString() content:c trigger:nil]
                withCompletionHandler:nil];
}
