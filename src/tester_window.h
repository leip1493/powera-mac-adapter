#ifndef POWERA_TESTER_WINDOW_H
#define POWERA_TESTER_WINDOW_H

#import <AppKit/AppKit.h>
#include "gip_usb.h"

typedef void (^PowerATesterStateReader)(gip_gamepad_state_t *outState);
typedef void (^PowerATesterRumbleSender)(uint8_t left, uint8_t right, uint8_t duration10ms);
typedef void (^PowerATesterVisibilityCallback)(BOOL isOpen);

@interface PowerATesterWindowController : NSObject <NSWindowDelegate>
@property (nonatomic, readonly, getter=isVisible) BOOL visible;

- (instancetype)initWithStateReader:(PowerATesterStateReader)reader
                       rumbleSender:(PowerATesterRumbleSender)rumble
                 onVisibilityChange:(PowerATesterVisibilityCallback)onVis;
- (void)showWithSpanish:(BOOL)isEs;
- (void)updateLanguage:(BOOL)isEs;
- (void)closeIfOpen;
@end

#endif /* POWERA_TESTER_WINDOW_H */
