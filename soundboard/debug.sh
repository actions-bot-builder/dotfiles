#!/bin/bash
echo "🎧 Play a sound in the soundboard, then press Enter here..."
read

# Dump all PipeWire nodes, extract only active Audio Sinks, and print their raw property maps
pw-dump | jq '
  .[] |
  select(.type=="PipeWire:Interface:Node" and .info.props["media.class"]=="Stream/Output/Audio") |
  .info.props |
  {
    "Node Name": .["node.name"],
    "App Name": .["application.name"],
    "Media Name": .["media.name"],
    "Process Name": .["application.process.binary"]
  }
'
