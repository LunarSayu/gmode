name: Build GMode

on:
  push:
    branches: [ main, master ]
  workflow_dispatch:

permissions:
  contents: write

jobs:
  build:
    name: Build (Android64)
    runs-on: ubuntu-latest
    defaults:
      run:
        working-directory: bot
    steps:
      - name: Checkout repository
        uses: actions/checkout@v4

      - name: Build Geode mod
        uses: geode-sdk/build-geode-mod@main
        with:
          target: Android64
          sdk: v6.1.0
          combine: false
          path: bot

      - name: Upload .geode artifact
        uses: actions/upload-artifact@v4
        with:
          name: GMode-Android64
          path: bot/build/*.geode
          if-no-files-found: warn
          retention-days: 30
