// OpenRiseOfNations, macOS shell (AppKit + Metal): one window with an MTKView. Everything else (options, menus, games,
// LAN) is the shared application (apps/shared/app.hpp), the same code the SDL / OpenGL edition runs; this file only
// opens the window, turns AppKit events into App input calls and brackets the Metal frames.
//
// Usage: see apps/shared/app.hpp.
#import <Cocoa/Cocoa.h>
#import <Metal/Metal.h>
#import <MetalKit/MetalKit.h>

#define RON_APPKIT_CONSTANTS
#include "app.hpp"

#include <map>
#include <memory>
#include <string>

#include "assets/cursors.hpp"
#include "assets/tga.hpp"
#include "renderer.hpp"

namespace {

// The game's cursor `cid` (Data/cursors.xml rows cut from their TGA sheets) as an NSCursor.
NSCursor* game_cursor_image(const ron::GameFiles& files, int cid) {
	const std::vector<ron::CursorRow> rows = ron::load_cursors(files);
	if (cid < 0 || size_t(cid) >= rows.size()) return [NSCursor arrowCursor];
	const ron::CursorRow& r = rows[size_t(cid)];
	try {
		const ron::Image img = ron::parse_tga(ron::read_file(files.resolve(r.file)));
		NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nil
		                                                               pixelsWide:r.xs
		                                                               pixelsHigh:r.ys
		                                                            bitsPerSample:8
		                                                          samplesPerPixel:4
		                                                                 hasAlpha:YES
		                                                                 isPlanar:NO
		                                                           colorSpaceName:NSDeviceRGBColorSpace
		                                                              bytesPerRow:r.xs * 4
		                                                             bitsPerPixel:32];
		for (int y = 0; y < r.ys; y++) {
			for (int x = 0; x < r.xs; x++) {
				const int sx = r.x + x, sy = r.y + y;
				uint8_t* d = rep.bitmapData + (y * r.xs + x) * 4;
				if (sx < img.width && sy < img.height) std::memcpy(d, &img.rgba[size_t(sy * img.width + sx) * 4], 4);
				else std::memset(d, 0, 4);
			}
		}
		NSImage* image = [[NSImage alloc] initWithSize:NSMakeSize(r.xs, r.ys)];
		[image addRepresentation:rep];
		return [[NSCursor alloc] initWithImage:image hotSpot:NSMakePoint(r.hot_x, r.hot_y)];
	} catch (const std::exception&) {
		return [NSCursor arrowCursor];
	}
}

// A key event in the shared shape: macOS virtual key code, the first character ignoring modifiers (lower case).
KeyEvent key_event(NSEvent* e, bool down) {
	KeyEvent k;
	k.keyCode = e.keyCode;
	NSString* s = e.charactersIgnoringModifiers.lowercaseString;
	k.ch = s.length ? uint32_t([s characterAtIndex:0]) : 0;
	k.modifierFlags = uint32_t(e.modifierFlags);
	k.repeat = e.isARepeat;
	k.down = down;
	return k;
}

}  // namespace

class MacShell;

@interface RonView : MTKView <MTKViewDelegate>
@property(nonatomic, assign) MacShell* shell;
@end

class MacShell : public Shell {
public:
	NSWindow* window = nil;
	RonView* view = nil;
	App* app = nullptr;
	id<CAMetalDrawable> drawable = nil;
	bool in_frame = false, text_on = false;

	// ---- Host
	void set_title(const std::string& t) override { window.title = @(t.c_str()); }
	Sz drawable_size() override {
		if (!view) return Sz(1280, 800);
		return Sz(view.drawableSize.width, view.drawableSize.height);
	}
	bool focused_mouse(Pt& mouse, Sz& win) override {
		if (!window || !window.isKeyWindow) return false;
		const NSPoint p = [view convertPoint:[window mouseLocationOutsideOfEventStream] fromView:nil];
		const NSSize b = view.bounds.size;
		if (p.x < 0 || p.y < 0 || p.x >= b.width || p.y >= b.height) return false;
		mouse = Pt(p.x, b.height - p.y), win = Sz(b.width, b.height);
		return true;
	}
	void* game_cursor(int cid) override {
		auto it = cursors_.find(cid);
		if (it != cursors_.end()) return (__bridge void*)it->second;
		if (!files_ || files_->root() != app->dir()) files_ = std::make_unique<ron::GameFiles>(app->dir());
		NSCursor* c = game_cursor_image(*files_, cid);
		cursors_[cid] = c;
		return (__bridge void*)c;
	}
	void text_input(bool on) override { text_on = on; }
	std::vector<std::pair<int, int>> display_modes() override {
		std::vector<std::pair<int, int>> out;
		const CGDirectDisplayID disp = window.screen ? [window.screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue]
		                                             : CGMainDisplayID();
		NSDictionary* opts = @{(__bridge NSString*)kCGDisplayShowDuplicateLowResolutionModes: @YES};
		CFArrayRef modes = CGDisplayCopyAllDisplayModes(disp, (__bridge CFDictionaryRef)opts);
		if (modes) {
			for (CFIndex i = 0; i < CFArrayGetCount(modes); i++) {
				CGDisplayModeRef m = (CGDisplayModeRef)CFArrayGetValueAtIndex(modes, i);
				if (!CGDisplayModeIsUsableForDesktopGUI(m)) continue;
				out.push_back({int(CGDisplayModeGetPixelWidth(m)), int(CGDisplayModeGetPixelHeight(m))});
				out.push_back({int(CGDisplayModeGetWidth(m)), int(CGDisplayModeGetHeight(m))});
			}
			CFRelease(modes);
		}
		std::sort(out.begin(), out.end(), [](auto a, auto b) { return a.first != b.first ? a.first > b.first : a.second > b.second; });
		out.erase(std::unique(out.begin(), out.end()), out.end());
		out.erase(std::remove_if(out.begin(), out.end(), [](auto m) { return m.first < 800 || m.second < 600; }), out.end());
		return out;
	}
	bool fullscreen() override { return window && (window.styleMask & NSWindowStyleMaskFullScreen); }
	void set_fullscreen(bool on) override {
		if (window && fullscreen() != on) [window toggleFullScreen:nil];
	}
	std::string system_language() override {
		NSString* l = NSLocale.preferredLanguages.firstObject;
		return l ? std::string(l.UTF8String).substr(0, 2) : std::string();
	}

	// ---- Shell
	void* native_window() override { return (__bridge void*)window; }
	Sz window_size() override {
		if (!view) return Sz(1280, 800);
		return Sz(view.bounds.size.width, view.bounds.size.height);
	}
	bool begin_frame() override {
		drawable = view.currentDrawable;
		if (!drawable) return false;
		ron::gfx::metal_begin_frame(drawable.texture);
		return true;
	}
	void end_frame() override {
		ron::gfx::metal_end_frame(drawable);
		drawable = nil;
	}
	void set_cursor(void* c) override {
		if (c) [(__bridge NSCursor*)c set];
	}
	// The nested loop of modal script popups: dispatch the pending events (the caller draws the frame).
	bool pump_events() override {
		for (;;) {
			NSEvent* e = [NSApp nextEventMatchingMask:NSEventMaskAny
			                                untilDate:[NSDate dateWithTimeIntervalSinceNow:1.0 / 60.0]
			                                   inMode:NSDefaultRunLoopMode
			                                  dequeue:YES];
			if (!e) break;
			[NSApp sendEvent:e];
		}
		return !app->quitting();
	}

	Pt ui_point(NSEvent* e) {
		const NSPoint p = [view convertPoint:e.locationInWindow fromView:nil];
		return Pt(p.x, view.bounds.size.height - p.y);
	}

private:
	std::map<int, NSCursor*> cursors_;
	std::unique_ptr<ron::GameFiles> files_;
};

@implementation RonView {
	NSTrackingArea* _tracking;
	BOOL _left, _right;
}
- (BOOL)acceptsFirstResponder {
	return YES;
}
- (BOOL)acceptsFirstMouse:(NSEvent*)event {
	return YES;
}
// ---- frames
- (void)mtkView:(MTKView*)view drawableSizeWillChange:(CGSize)size {
}
- (void)drawInMTKView:(MTKView*)view {
	MacShell* s = self.shell;
	if (!s || s->in_frame) return;  // (a nested popup loop draws its own frames)
	s->in_frame = true;
	s->app->frame();
	s->in_frame = false;
	if (s->app->quitting()) [NSApp terminate:nil];
}
// ---- keys
- (void)keyDown:(NSEvent*)event {
	MacShell* s = self.shell;
	s->app->key(key_event(event, true));
	if (s->text_on && event.characters.length) {
		const unichar c = [event.characters characterAtIndex:0];
		if (c >= 32 && c != 127 && (c < 0xF700 || c > 0xF8FF)) s->app->text(event.characters.UTF8String);
	}
}
- (void)keyUp:(NSEvent*)event {
	self.shell->app->key(key_event(event, false));
}
- (void)flagsChanged:(NSEvent*)event {
	self.shell->app->modifiers(uint32_t(event.modifierFlags));
}
// ---- mouse (UI points, top-left origin)
- (void)updateTrackingAreas {
	[super updateTrackingAreas];
	if (_tracking) [self removeTrackingArea:_tracking];
	_tracking = [[NSTrackingArea alloc] initWithRect:self.bounds
	                                         options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited | NSTrackingActiveInKeyWindow |
	                                                 NSTrackingInVisibleRect | NSTrackingCursorUpdate
	                                           owner:self
	                                        userInfo:nil];
	[self addTrackingArea:_tracking];
}
- (void)cursorUpdate:(NSEvent*)event {
	MacShell* s = self.shell;
	s->set_cursor(s->app->cursor_at(s->ui_point(event)));
}
- (void)mouseEntered:(NSEvent*)event {
	self.shell->app->mouse_inside(true);
}
- (void)mouseExited:(NSEvent*)event {
	self.shell->app->mouse_inside(false);
}
- (void)moved:(NSEvent*)event {
	MacShell* s = self.shell;
	s->app->mouse_moved(s->ui_point(event), _left, _right, Pt(event.deltaX, event.deltaY));
}
- (void)mouseMoved:(NSEvent*)event {
	[self moved:event];
}
- (void)mouseDragged:(NSEvent*)event {
	[self moved:event];
}
- (void)rightMouseDragged:(NSEvent*)event {
	[self moved:event];
}
- (void)mouseDown:(NSEvent*)event {
	_left = YES;
	MacShell* s = self.shell;
	s->app->mouse_down(s->ui_point(event), false, uint32_t(event.modifierFlags), int(event.clickCount));
}
- (void)mouseUp:(NSEvent*)event {
	_left = NO;
	MacShell* s = self.shell;
	s->app->mouse_up(s->ui_point(event), false, uint32_t(event.modifierFlags));
}
- (void)rightMouseDown:(NSEvent*)event {
	_right = YES;
	MacShell* s = self.shell;
	s->app->mouse_down(s->ui_point(event), true, uint32_t(event.modifierFlags), int(event.clickCount));
}
- (void)rightMouseUp:(NSEvent*)event {
	_right = NO;
	MacShell* s = self.shell;
	s->app->mouse_up(s->ui_point(event), true, uint32_t(event.modifierFlags));
}
- (void)scrollWheel:(NSEvent*)event {
	MacShell* s = self.shell;
	s->app->scroll(s->ui_point(event), event.scrollingDeltaX, event.scrollingDeltaY, event.hasPreciseScrollingDeltas);
}
- (void)magnifyWithEvent:(NSEvent*)event {
	MacShell* s = self.shell;
	s->app->magnify(s->ui_point(event), float(event.magnification));
}
@end

// The app delegate: the window is created once the app has finished launching (inside [NSApp run]).
@interface RonAppDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
@property(nonatomic, assign) MacShell* shell;
@property(nonatomic, assign) const AppOptions* options;
@end

@implementation RonAppDelegate
- (void)applicationDidFinishLaunching:(NSNotification*)notification {
	if (@available(macOS 14.0, *)) [NSApp activate];
	else [NSApp activateIgnoringOtherApps:YES];
	MacShell* s = self.shell;
	NSRect frame = NSMakeRect(0, 0, 1440, 900);
	if (NSScreen* screen = NSScreen.mainScreen) {
		const NSRect vis = screen.visibleFrame;
		frame.size.width = std::min<CGFloat>(frame.size.width, std::floor(vis.size.width * 0.92));
		frame.size.height = std::min<CGFloat>(frame.size.height, std::floor(vis.size.height * 0.92));
	}
	s->window = [[NSWindow alloc] initWithContentRect:frame
	                                        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable |
	                                                  NSWindowStyleMaskMiniaturizable
	                                          backing:NSBackingStoreBuffered
	                                            defer:NO];
	s->window.releasedWhenClosed = NO;
	s->window.title = @"OpenRiseOfNations";
	s->window.contentMinSize = NSMakeSize(640, 480);
	s->window.delegate = self;
	s->view = [[RonView alloc] initWithFrame:frame device:ron::gfx::metal_device()];
	s->view.colorPixelFormat = ron::gfx::kOutputFormat;
	s->view.framebufferOnly = YES;
	s->view.shell = s;
	s->view.delegate = s->view;
	s->window.contentView = s->view;
	if (!s->app->resolve_game_dir(*self.options) || s->app->start(*self.options) >= 0) {
		[NSApp terminate:nil];
		return;
	}
	[s->window center];
	[s->window makeKeyAndOrderFront:nil];
	[s->window makeFirstResponder:s->view];
	[s->window orderFrontRegardless];
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)sender {
	return YES;
}
- (void)applicationWillTerminate:(NSNotification*)notification {
	self.shell->app->shutdown();
}
@end

int main(int argc, char** argv) {
	@autoreleasepool {
		AppOptions opts;
		if (const int r = parse_app_options(argc, argv, opts); r >= 0) return r;
		id<MTLDevice> device = MTLCreateSystemDefaultDevice();
		if (!device) {
			std::fprintf(stderr, "no Metal device\n");
			return 1;
		}
		ron::gfx::metal_init(device, [device newCommandQueue]);
		static MacShell shell;
		static App app(&shell);
		shell.app = &app;
		if (!opts.snapshot.empty()) {  // headless: no window
			if (!app.resolve_game_dir(opts)) return 1;
			const int code = app.snapshot(opts);
			app.shutdown();
			return code;
		}
		NSApplication* nsapp = [NSApplication sharedApplication];
		[nsapp setActivationPolicy:NSApplicationActivationPolicyRegular];
		NSMenu* menuBar = [NSMenu new];
		NSMenuItem* appItem = [NSMenuItem new];
		[menuBar addItem:appItem];
		NSMenu* appMenu = [NSMenu new];
		[appMenu addItemWithTitle:@"Quit OpenRiseOfNations" action:@selector(terminate:) keyEquivalent:@"q"];
		appItem.submenu = appMenu;
		nsapp.mainMenu = menuBar;
		static RonAppDelegate* delegate = [RonAppDelegate new];
		delegate.shell = &shell;
		delegate.options = &opts;
		nsapp.delegate = delegate;
		[nsapp run];
	}
	return 0;
}
