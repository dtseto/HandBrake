/*  HBFiltersCellView.m $

 This file is part of the HandBrake source code.
 Homepage: <http://handbrake.fr/>.
 It may be used under the terms of the GNU General Public License. */

#import "HBFiltersCellView.h"
#import "HBFilter+UIAdditions.h"

@import HandBrakeKit;

@implementation HBFiltersCellView

- (IBAction)HB_hqdn3dNeonButtonChanged:(NSButton *)sender
{
    if ([self.objectValue isKindOfClass:[HBFilter class]])
    {
        HBFilter *filter = (HBFilter *)self.objectValue;
        if (filter.supportsHQDN3DNeon)
        {
            filter.hqdn3dNeonEnabled = sender.state == NSControlStateValueOn;
        }
    }
}

- (void)setObjectValue:(id)objectValue
{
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
        self.hqdn3dNeonButton.hidden = !supportsHQDN3DNeon;
        self.hqdn3dNeonButton.state = supportsHQDN3DNeon && filter.hqdn3dNeonEnabled ? NSControlStateValueOn : NSControlStateValueOff;
        if (supportsHQDN3DNeon)
        {
            self.hqdn3dNeonButton.target = self;
            self.hqdn3dNeonButton.action = @selector(HB_hqdn3dNeonButtonChanged:);
        }
        self.hqdn3dNeonButton.toolTip = NSLocalizedStringWithDefaultValue(
            @"HQDN3DNeonTooltip", nil, NSBundle.mainBundle,
            @"Experimental ARM NEON H/V path for 8-bit 4:2:0; other formats fall back to CPU.",
            @"HQDN3D experimental backend description");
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

