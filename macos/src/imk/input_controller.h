#pragma once

#import <InputMethodKit/InputMethodKit.h>

// Info.plist 的 InputMethodServerControllerClass。
@interface MSInputController : IMKInputController
// 系统菜单和离线包检查使用同一份菜单定义。
+ (NSMenu *)inputMenuForTarget:(MSInputController *)target;
// 输入源被切到别的输入法（终止停用，参考实现 Deactivate → ClientDeactivated）。
- (void)msimeTerminalDeactivate;
// 系统仍认为本控制器处于激活状态、但会话已被 msimeTerminalDeactivate 关掉时，重新激活会话。
- (void)msimeResumeIfServerActive;
@end
