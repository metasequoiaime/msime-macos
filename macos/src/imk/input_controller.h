#pragma once

#import <InputMethodKit/InputMethodKit.h>

// Info.plist 的 InputMethodServerControllerClass。
@interface MSInputController : IMKInputController
// 输入源被切到别的输入法（终止停用，参考实现 Deactivate → ClientDeactivated）。
- (void)msimeTerminalDeactivate;
@end
