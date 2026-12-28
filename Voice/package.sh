#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
bash Voice/prepare.sh
out="$PWD/.build"
xcodebuild -scheme LiveContainer -configuration Release -sdk iphoneos -arch arm64 \
    -derivedDataPath "$out/Derived" CODE_SIGNING_ALLOWED=NO IPHONEOS_DEPLOYMENT_TARGET=17.4 build
app="$out/Derived/Build/Products/Release-iphoneos/LiveContainer.app"
shared="$app/Frameworks/LiveContainerShared.framework/LiveContainerShared"
for key in LCVoiceSupport LCVoiceLabController VoiceUnitMode VoiceInputDB VoiceMonitorDB VoicePitchOn; do
    LC_ALL=C grep -aq "$key" "$shared"
done
LC_ALL=C grep -aq VoiceSettings "$app/Frameworks/LiveContainerSwiftUI.framework/LiveContainerSwiftUI"
stage=$(mktemp -d "$out/package.XXXXXX")
mkdir "$stage/Payload"
ditto "$app" "$stage/Payload/LiveContainer.app"
cd "$stage"
zip -qry LiveContainer-AudioRouter.ipa Payload -x 'Payload/LiveContainer.app/Frameworks/SideStoreSupport.framework/*'
unzip -tq LiveContainer-AudioRouter.ipa
mv LiveContainer-AudioRouter.ipa "$out/"
echo "$out/LiveContainer-AudioRouter.ipa"
