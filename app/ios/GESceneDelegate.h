// GESceneDelegate.h — the app delegate and the UIScene lifecycle (iOS only).
// The scene delegate is named by Info.plist's UIApplicationSceneManifest and by
// GEAppDelegate. See GESceneDelegate.m for why both are ours and not SDL's.
#pragma once

#import <UIKit/UIKit.h>

/// main()'s UIApplicationMain delegate (1.1.0; SDL2's SDLUIKitDelegate before).
@interface GEAppDelegate : UIResponder <UIApplicationDelegate>
@end

@interface GESceneDelegate : UIResponder <UIWindowSceneDelegate>
@end

/// ge_ios_main.m: boot the engine one run-loop hop from now, once per process.
void geIosScheduleEngineBoot(void);
