#pragma once
#import <UIKit/UIKit.h>

// Relative vertical drag continues past the rim, including through zero.
@interface LCVoiceDial : UIControl
@property(nonatomic) float value;
@property(nonatomic) float initial;
@property(nonatomic) CGFloat originY;
@end

@implementation LCVoiceDial
- (instancetype)initWithFrame:(CGRect)frame {
    if ((self=[super initWithFrame:frame])) {
        self.backgroundColor=UIColor.clearColor;
        self.isAccessibilityElement=YES;
        self.accessibilityTraits=UIAccessibilityTraitAdjustable;
        UITapGestureRecognizer *tap=[[UITapGestureRecognizer alloc] initWithTarget:self action:@selector(zero)];
        tap.numberOfTapsRequired=2;
        [self addGestureRecognizer:tap];
    }
    return self;
}
- (void)setValue:(float)value {
    _value=fminf(12,fmaxf(-12,roundf(value*100)/100));
    self.accessibilityValue=[NSString stringWithFormat:@"%+.2f st",_value];
    [self setNeedsDisplay];
}
- (void)change:(float)value {
    if (!self.enabled) return;
    self.value=value;
    [self sendActionsForControlEvents:UIControlEventValueChanged];
}
- (void)zero { [self change:0]; }
- (void)accessibilityIncrement { [self change:_value+.1f]; }
- (void)accessibilityDecrement { [self change:_value-.1f]; }
- (BOOL)beginTrackingWithTouch:(UITouch *)touch withEvent:(UIEvent *)event {
    _initial=_value;
    _originY=[touch locationInView:self.window].y;
    return YES;
}
- (BOOL)continueTrackingWithTouch:(UITouch *)touch withEvent:(UIEvent *)event {
    CGFloat dy=_originY-[touch locationInView:self.window].y;
    [self change:_initial+dy/14];
    return YES;
}
- (void)drawRect:(CGRect)rect {
    CGPoint center=CGPointMake(CGRectGetMidX(self.bounds),CGRectGetMidY(self.bounds)+3);
    CGFloat r=MIN(self.bounds.size.width,self.bounds.size.height)*.42;
    CGFloat mid=-M_PI_2, range=M_PI*.75, angle=mid+range*_value/12;
    UIBezierPath *rail=[UIBezierPath bezierPathWithArcCenter:center radius:r startAngle:mid-range endAngle:mid+range clockwise:YES];
    rail.lineWidth=6;
    rail.lineCapStyle=kCGLineCapRound;
    [[UIColor colorWithWhite:1 alpha:.19] setStroke];
    [rail stroke];
    UIBezierPath *arc=[UIBezierPath bezierPathWithArcCenter:center radius:r startAngle:mid endAngle:angle clockwise:_value>=0];
    arc.lineWidth=6;
    arc.lineCapStyle=kCGLineCapRound;
    [arc moveToPoint:CGPointMake(center.x+cos(angle)*(r-14),center.y+sin(angle)*(r-14))];
    [arc addLineToPoint:CGPointMake(center.x+cos(angle)*r,center.y+sin(angle)*r)];
    [self.tintColor setStroke];
    [arc stroke];
}
@end
