/*  HBFiltersCellView.m $

 This file is part of the HandBrake source code.
 Homepage: <http://handbrake.fr/>.
 It may be used under the terms of the GNU General Public License. */

#import "HBFiltersCellView.h"
#import "HBFilter+UIAdditions.h"

@import HandBrakeKit;

static void *HBAccelerationObservationContext = &HBAccelerationObservationContext;

@implementation HBFiltersCellView

- (void)HB_stopObservingFilter:(id)object
{
    if ([object isKindOfClass:[HBFilter class]])
    {
        HBFilter *filter = object;
        if (filter.supportsHQDN3DNeon)
            [filter removeObserver:self forKeyPath:@"hqdn3dNeonEnabled" context:HBAccelerationObservationContext];
        else if (filter.supportsVimage)
            [filter removeObserver:self forKeyPath:@"vimageEnabled" context:HBAccelerationObservationContext];
    }
}

- (void)dealloc
{
    [self HB_stopObservingFilter:self.objectValue];
}

- (void)observeValueForKeyPath:(NSString *)keyPath ofObject:(id)object change:(NSDictionary *)change context:(void *)context
{
    if (context != HBAccelerationObservationContext)
    {
        [super observeValueForKeyPath:keyPath ofObject:object change:change context:context];
        return;
    }
    HBFilter *filter = object;
    BOOL enabled = filter.supportsHQDN3DNeon ? filter.hqdn3dNeonEnabled : filter.vimageEnabled;
    self.hqdn3dNeonButton.state = enabled ? NSControlStateValueOn : NSControlStateValueOff;
    [self HB_updateAccelerationTitle];
}

- (void)HB_updateAccelerationTitle
{
    HBFilter *filter = (HBFilter *)self.objectValue;
    NSString *backend = filter.supportsHQDN3DNeon ? @"HQDN3D NEON" : @"Accelerate/vImage";
    NSString *state = self.hqdn3dNeonButton.state == NSControlStateValueOn ? @"ON (requested)" : @"OFF";
    self.hqdn3dNeonButton.title = [NSString stringWithFormat:@"%@: %@", backend, state];
}

- (IBAction)HB_hqdn3dNeonButtonChanged:(NSButton *)sender
{
    if ([self.objectValue isKindOfClass:[HBFilter class]])
    {
        HBFilter *filter = (HBFilter *)self.objectValue;
        if (filter.supportsHQDN3DNeon)
        {
            filter.hqdn3dNeonEnabled = sender.state == NSControlStateValueOn;
        }
        else if (filter.supportsVimage)
        {
            filter.vimageEnabled = sender.state == NSControlStateValueOn;
        }
        [self HB_updateAccelerationTitle];
    }
}

- (void)setObjectValue:(id)objectValue
{
    [self HB_stopObservingFilter:self.objectValue];
    if (self.objectValue)
    {
        [self.presetsPopUpButton unbind:@"selectedValue"];
        [self.tunesPopUpButton unbind:@"selectedValue"];
    }

    [self willChangeValueForKey:@"objectValue"];
    [super setObjectValue:objectValue];
    [self didChangeValueForKey:@"objectValue"];

    self.hqdn3dNeonButton.hidden = YES;
    self.hqdn3dNeonButton.state = NSControlStateValueOff;
    self.hqdn3dNeonButton.target = nil;
    self.hqdn3dNeonButton.action = NULL;
    if ([objectValue isKindOfClass:[HBFilter class]])
    {
        HBFilter *filter = (HBFilter *)objectValue;

        HBFilterPresetTransformer *presetsTransformer = [[HBFilterPresetTransformer alloc] initWithWithFilterID:filter.filterID];
        HBFilterTuneTransformer   *tunesTransformer = [[HBFilterTuneTransformer alloc] initWithWithFilterID:filter.filterID];

        [self.presetsPopUpButton bind:@"selectedValue" toObject:self
                          withKeyPath:@"objectValue.preset"
                              options:@{NSValueTransformerBindingOption: presetsTransformer}];

        [self.tunesPopUpButton bind:@"selectedValue" toObject:self
                        withKeyPath:@"objectValue.tune"
                            options:@{NSValueTransformerBindingOption: tunesTransformer}];

        BOOL supportsHQDN3DNeon = filter.supportsHQDN3DNeon;
        BOOL supportsVimage = filter.supportsVimage;
        self.hqdn3dNeonButton.hidden = !(supportsHQDN3DNeon || supportsVimage);
        self.hqdn3dNeonButton.state = ((supportsHQDN3DNeon && filter.hqdn3dNeonEnabled) ||
                                      (supportsVimage && filter.vimageEnabled)) ? NSControlStateValueOn : NSControlStateValueOff;
        if (supportsHQDN3DNeon || supportsVimage)
        {
            self.hqdn3dNeonButton.target = self;
            self.hqdn3dNeonButton.action = @selector(HB_hqdn3dNeonButtonChanged:);
            [filter addObserver:self forKeyPath:supportsHQDN3DNeon ? @"hqdn3dNeonEnabled" : @"vimageEnabled"
                       options:0 context:HBAccelerationObservationContext];
        }
        [self HB_updateAccelerationTitle];
        self.hqdn3dNeonButton.toolTip = supportsHQDN3DNeon ?
            @"Opt in to ARM NEON for 8-bit planar 4:2:0; unsupported input uses CPU. Check the Activity Log for the selected path." :
            @"Opt in to Accelerate/vImage for 8-bit planar 4:2:0; Deblock supports weak settings only. Unsupported input or settings use CPU. Check the Activity Log for the selected path.";
    }
}

- (IBAction)remove:(id)sender
{
    if ([self.objectValue isKindOfClass:[HBFilter class]])
    {
        HBFilter *filter = (HBFilter *)self.objectValue;
        [filter.delegate removeFilter:filter];
    }
}

- (void)HB_updateUI
{
    BOOL darkAqua = NO;

    if (@available(macOS 10.14, *))
    {
        darkAqua = [self.effectiveAppearance bestMatchFromAppearancesWithNames:@[NSAppearanceNameDarkAqua]] == NSAppearanceNameDarkAqua ? YES : NO;
    }

    if (self.backgroundStyle == NSBackgroundStyleEmphasized)
    {
        [_removeButton setImage:[NSImage imageNamed:@"DeleteHighlight"]];
        [_removeButton setAlternateImage:[NSImage imageNamed:@"DeleteHighlightPressed"]];
    }
    else
    {
        [_removeButton setImage:[NSImage imageNamed:darkAqua ? @"DeleteHighlight" : @"Delete"]];
    }
}

- (void)setBackgroundStyle:(NSBackgroundStyle)backgroundStyle
{
    [super setBackgroundStyle:backgroundStyle];
    [self HB_updateUI];
}

- (void)viewDidChangeEffectiveAppearance
{
    [self HB_updateUI];
}

@end

