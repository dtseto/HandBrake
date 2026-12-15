#import <Cocoa/Cocoa.h>
@import HandBrakeKit;
#import "HBFiltersCellView.h"
@interface HBJob (ConversionProbe)
@property (nonatomic, readonly) NSDictionary *jobDict;
@end
@interface HBVideoFilters (PresetProbe)
- (void)writeToPreset:(HBMutablePreset *)preset;
- (void)applyPreset:(HBPreset *)preset jobSettings:(NSDictionary *)settings;
@end
#include "handbrake/handbrake.h"
#define CHECK(c, m) do { if (!(c)) { fprintf(stderr, "FAIL: %s\n", m); return 1; } } while (0)
int main(void) { @autoreleasepool {
 [NSApplication sharedApplication]; [HBCore initGlobal];
 NSButton *button = [[NSButton alloc] initWithFrame:NSMakeRect(0,0,300,24)]; button.buttonType=NSButtonTypeSwitch;
 HBFiltersCellView *cell=[[HBFiltersCellView alloc] initWithFrame:NSMakeRect(0,0,500,40)]; cell.hqdn3dNeonButton=button;
 NSArray *names=@[@"deblock",@"hqdn3d",@"lapsharp"];
 NSMutableArray *fs=[NSMutableArray array];
 for (NSString *name in names) {
  HBFilter *f=[[HBFilter alloc] initWithFilter:name preset:@"ultralight" tune:[name isEqual:@"deblock"]?@"medium":@"none" custom:@""];
  [fs addObject:f]; cell.objectValue=f;
  CHECK(!button.hidden && button.state==NSControlStateValueOff && button.action != NULL, "control defaults or visibility");
  CHECK([button.title containsString:[name isEqual:@"hqdn3d"]?@"NEON":@"vImage"], "backend label");
  if ([name isEqual:@"hqdn3d"]) f.hqdn3dNeonEnabled=YES; else f.vimageEnabled=YES;
  CHECK(button.state == NSControlStateValueOn && [button.title hasSuffix:@": ON (requested)"], "external model change refreshes control");
  if ([name isEqual:@"hqdn3d"]) f.hqdn3dNeonEnabled=NO; else f.vimageEnabled=NO;
  CHECK([button.title hasSuffix:@": OFF"], "explicit OFF label");
  [button performClick:nil];
  CHECK(button.state == NSControlStateValueOn && [button.title hasSuffix:@": ON (requested)"], "click toggles and displays ON");
  CHECK([name isEqual:@"hqdn3d"]?f.hqdn3dNeonEnabled:f.vimageEnabled, "button -> model");
  [button performClick:nil];
  CHECK(button.state == NSControlStateValueOff && [button.title hasSuffix:@": OFF"] && !([name isEqual:@"hqdn3d"]?f.hqdn3dNeonEnabled:f.vimageEnabled), "second click toggles and displays OFF");
  [button performClick:nil];
  HBFilter *copied=[f copy]; CHECK([name isEqual:@"hqdn3d"]?copied.hqdn3dNeonEnabled:copied.vimageEnabled, "copy");
  NSError *err=nil; NSData *data=[NSKeyedArchiver archivedDataWithRootObject:f requiringSecureCoding:YES error:&err];
  HBFilter *decoded=[NSKeyedUnarchiver unarchivedObjectOfClass:[HBFilter class] fromData:data error:&err];
  CHECK(decoded && ([name isEqual:@"hqdn3d"]?decoded.hqdn3dNeonEnabled:decoded.vimageEnabled), "secure archive");
 }
 HBFilter *unsupported=[[HBFilter alloc] initWithFilter:@"unsharp" preset:@"ultralight" tune:@"none" custom:@""]; cell.objectValue=unsupported;
 CHECK(button.hidden && button.action==NULL && button.target==nil, "unsupported row reuse");
 fprintf(stderr,"CHECKPOINT: controls done\n");
 HBPresetsManager *manager=[[HBPresetsManager alloc] init]; [manager generateBuiltInPresets];
 HBMutablePreset *preset=[manager.defaultPreset mutableCopy];
 HBVideoFilters *vf=[[HBVideoFilters alloc] init]; for (HBFilter *f in fs) [vf insertObject:f inFiltersAtIndex:vf.filters.count];
 [vf writeToPreset:preset];
 CHECK([preset[@"PictureDenoiseBackend"] isEqual:@"neon"] && [preset[@"PictureDeblockBackend"] isEqual:@"vimage"] && [preset[@"PictureSharpenBackend"] isEqual:@"vimage"], "preset write");
 [preset cleanUp];
 CHECK([preset[@"PictureDenoiseBackend"] isEqual:@"neon"] && [preset[@"PictureDeblockBackend"] isEqual:@"vimage"] && [preset[@"PictureSharpenBackend"] isEqual:@"vimage"], "backend settings survive preset cleanup");
 fprintf(stderr,"CHECKPOINT: preset saved\n");
 HBVideoFilters *reload=[[HBVideoFilters alloc] init]; [reload applyPreset:preset jobSettings:@{}];
 for (NSString *name in names) { int id=hb_filter_get_from_name(name.UTF8String); HBFilter *found=nil; for(HBFilter *f in reload.filters) if(f.filterID==id) found=f; CHECK(found && ([name isEqual:@"hqdn3d"]?found.hqdn3dNeonEnabled:found.vimageEnabled), "preset reload"); }
 HBMutablePreset *legacy=[preset mutableCopy]; legacy[@"PictureDenoiseBackend"]=@"cpu"; legacy[@"PictureSharpenBackend"]=@"cpu"; legacy[@"PictureDeblockBackend"]=@"cpu"; HBVideoFilters *off=[[HBVideoFilters alloc] init]; [off applyPreset:legacy jobSettings:@{}];
 for(HBFilter *f in off.filters) CHECK(!f.vimageEnabled && !f.hqdn3dNeonEnabled, "CPU default");
 fprintf(stderr,"CHECKPOINT: presets tested\n");
 dispatch_queue_t q=dispatch_queue_create("gui.accel.test",DISPATCH_QUEUE_SERIAL); dispatch_semaphore_t sem=dispatch_semaphore_create(0);
 HBCore *core=[[HBCore alloc] initWithLogLevel:1 queue:q];
 NSString *fixture=NSProcessInfo.processInfo.environment[@"HB_TEST_FIXTURE"];
 NSString *outputDir=NSProcessInfo.processInfo.environment[@"HB_TEST_OUTPUT_DIR"];
 CHECK(fixture.length && outputDir.length, "set HB_TEST_FIXTURE and HB_TEST_OUTPUT_DIR");
 [core scanURLs:@[[NSURL fileURLWithPath:fixture]] titleIndex:0 previews:1 minDuration:0 maxDuration:0 keepPreviews:NO hardwareDecoder:NO keepDuplicateTitles:NO progressHandler:^(HBState s, HBProgress p, NSString *i) {} completionHandler:^(HBCoreResult result){dispatch_semaphore_signal(sem);}];
 CHECK(dispatch_semaphore_wait(sem,dispatch_time(DISPATCH_TIME_NOW,30*NSEC_PER_SEC))==0 && core.titles.count>0,"fixture scan");
 HBJob *job=[[HBJob alloc] initWithTitle:core.titles.firstObject preset:preset];
 NSDictionary *dict=job.jobDict; NSArray *list=dict[@"Filters"][@"FilterList"]; CHECK(list, "job filter list");
 for (NSString *name in names) { int id=hb_filter_get_from_name(name.UTF8String); NSDictionary *found=nil; for(NSDictionary *entry in list) if([entry[@"ID"] intValue]==id) found=entry; CHECK(found && [found[@"Settings"][@"implementation"] isEqual:([name isEqual:@"hqdn3d"]?@"neon":@"vimage")], "job dictionary backend"); }
 job.destinationFolderURL=[NSURL fileURLWithPath:outputDir isDirectory:YES];
 job.destinationFileName=@"gui-accelerated-integration.mp4";
 job.hwDecodeUsage=HBJobHardwareDecoderUsageNone;
 __block HBCoreResultCode code=HBCoreResultCodeUnknown;
 [core encodeJob:job progressHandler:^(HBState s, HBProgress p, NSString *i) {} completionHandler:^(HBCoreResult r){code=r.code; dispatch_semaphore_signal(sem);}];
 CHECK(dispatch_semaphore_wait(sem,dispatch_time(DISPATCH_TIME_NOW,240*NSEC_PER_SEC))==0 && code==HBCoreResultCodeDone,"GUI-model encode");
 puts("PASS: three row labels/actions, copy/archive, preset reload, CPU default, scanned GUI job and encode");
 } return 0; }
