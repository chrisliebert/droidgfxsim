// ViewController.mm — GLKViewController shell: EAGLContext (OpenGL ES 3.0, ES 2.0 fallback)
// driving the shared Application / scene-graph renderers, with touch gestures.

#import <UIKit/UIKit.h>
#import <GLKit/GLKit.h>
#import <OpenGLES/ES3/gl.h>
#import <OpenGLES/ES3/glext.h>

#include <unistd.h>

#include "application/application.h"
#include "application/preset_autocycle.h"
#include "graphics/camera.h"
#include "graphics/gl2_renderer.h"
#include "graphics/gl3_renderer.h"
#include "graphics/renderer_interface.h"

@interface DroidGfxSimViewController : GLKViewController <GLKViewDelegate> {
    EAGLContext *_context;
    Application *_application;
    IRenderer *_renderer;
    CGPoint _lastPanLocation;
    GLint _lastWidth;
    GLint _lastHeight;
    droidgfxsim::PresetAutoCycle _autocycle;
}
@end

@implementation DroidGfxSimViewController

- (void)viewDidLoad {
    [super viewDidLoad];

    EAGLRenderingAPI api = kEAGLRenderingAPIOpenGLES3;
    _context = [[EAGLContext alloc] initWithAPI:api];
    if (!_context) {
        NSLog(@"OpenGL ES 3.0 context unavailable; falling back to 2.0");
        api = kEAGLRenderingAPIOpenGLES2;
        _context = [[EAGLContext alloc] initWithAPI:api];
    }
    if (!_context) {
        NSLog(@"CRITICAL: Unable to create EAGLContext");
        return;
    }

    GLKView *view = (GLKView *)self.view;
    view.context = _context;
    view.delegate = self;
    view.drawableDepthFormat = GLKViewDrawableDepthFormat24;
    view.drawableColorFormat = GLKViewDrawableColorFormatRGBA8888;
    view.multipleTouchEnabled = YES;
    self.preferredFramesPerSecond = 60;

    [EAGLContext setCurrentContext:_context];

    // The shared AssetManager resolves paths relative to the working directory and
    // falls back to "assets/<path>", so run from the bundle root (assets live in <App>.app/assets).
    NSString *resourcePath = [[NSBundle mainBundle] resourcePath];
    chdir([resourcePath fileSystemRepresentation]);

    _application = new Application();
    if (api == kEAGLRenderingAPIOpenGLES3) {
        NSLog(@"Creating OpenGL ES 3 renderer");
        _renderer = new GL3SceneGraphRenderer(_application->images);
    } else {
        NSLog(@"Creating OpenGL ES 2 renderer");
        _renderer = new GL2SceneGraphRenderer(_application->images);
    }

    // Opt-in automated walk-through of the scene presets and the shadows toggle, used by the
    // simulator test job: xcrun simctl launch <dev> com.droidgfxsim.app -DGSAutoCycle 10
    double autocycleSeconds = [[NSUserDefaults standardUserDefaults] doubleForKey:@"DGSAutoCycle"];
    if (autocycleSeconds > 0.0) {
        NSLog(@"DGSAutoCycle: %.1f s per step", autocycleSeconds);
        _autocycle.start(autocycleSeconds);
    }

    UIPanGestureRecognizer *pan = [[UIPanGestureRecognizer alloc] initWithTarget:self action:@selector(handlePan:)];
    pan.maximumNumberOfTouches = 1;
    [view addGestureRecognizer:pan];

    UIPanGestureRecognizer *pan2 = [[UIPanGestureRecognizer alloc] initWithTarget:self action:@selector(handleTwoFingerPan:)];
    pan2.minimumNumberOfTouches = 2;
    pan2.maximumNumberOfTouches = 2;
    [view addGestureRecognizer:pan2];

    UIPinchGestureRecognizer *pinch = [[UIPinchGestureRecognizer alloc] initWithTarget:self action:@selector(handlePinch:)];
    [view addGestureRecognizer:pinch];

    UITapGestureRecognizer *tap = [[UITapGestureRecognizer alloc] initWithTarget:self action:@selector(handleTap:)];
    [view addGestureRecognizer:tap];
}

- (void)dealloc {
    if (_context) [EAGLContext setCurrentContext:_context];
    delete _renderer;
    _renderer = nullptr;
    if (_application) {
        if (_application->scenegraph_root) {
            scenegraph::destroy(_application->scenegraph_root);
            _application->scenegraph_root = nullptr;
        }
        delete _application;
        _application = nullptr;
    }
    if ([EAGLContext currentContext] == _context) [EAGLContext setCurrentContext:nil];
}

- (BOOL)prefersStatusBarHidden { return YES; }
- (BOOL)prefersHomeIndicatorAutoHidden { return YES; }

#pragma mark - Gestures

- (void)handlePan:(UIPanGestureRecognizer *)g {
    CGPoint p = [g locationInView:self.view];
    if (g.state == UIGestureRecognizerStateBegan) {
        _lastPanLocation = p;
    } else if (g.state == UIGestureRecognizerStateChanged && _application && _application->camera) {
        double dx = p.x - _lastPanLocation.x;
        double dy = p.y - _lastPanLocation.y;
        _lastPanLocation = p;
        const double sensitivity = 0.005;
        _application->camera->aim(-dx * sensitivity, -dy * sensitivity);
        _application->camera->update();
    }
}

- (void)handleTwoFingerPan:(UIPanGestureRecognizer *)g {
    if (g.state != UIGestureRecognizerStateChanged || !_application || !_application->camera) return;
    CGPoint t = [g translationInView:self.view];
    [g setTranslation:CGPointZero inView:self.view];
    const double factor = 0.05;
    if (t.x > 0) _application->camera->moveRight(t.x * factor);
    else if (t.x < 0) _application->camera->moveLeft(-t.x * factor);
    _application->camera->position.y -= static_cast<float>(t.y * factor);
    _application->camera->update();
}

- (void)handlePinch:(UIPinchGestureRecognizer *)g {
    if (g.state != UIGestureRecognizerStateChanged || !_application || !_application->camera) return;
    double delta = (g.scale - 1.0) * 10.0;
    g.scale = 1.0;
    if (delta > 0) _application->camera->moveForward(delta);
    else _application->camera->moveBackward(-delta);
    _application->camera->update();
}

- (void)handleTap:(UITapGestureRecognizer *)g {
    if (g.state == UIGestureRecognizerStateEnded && _application) {
        _application->shootProjectile(35.0f);  // same as Space on desktop
    }
}

#pragma mark - GLKViewController / GLKViewDelegate

- (void)update {
    if (_application) _application->step();
}

- (void)glkView:(GLKView *)view drawInRect:(CGRect)rect {
    if (!_application || !_renderer) return;
    GLint w = static_cast<GLint>(view.drawableWidth);
    GLint h = static_cast<GLint>(view.drawableHeight);
    if (w != _lastWidth || h != _lastHeight) {
        _lastWidth = w;
        _lastHeight = h;
        _application->resize(w, h);
    }
    _autocycle.tick(_application, _renderer);
    glViewport(0, 0, w, h);
    _application->render(_renderer);
}

@end
