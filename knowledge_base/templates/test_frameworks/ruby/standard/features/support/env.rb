# frozen_string_literal: true

require "simplecov"
SimpleCov.command_name "cucumber"
SimpleCov.start { add_filter "/features/" }

$LOAD_PATH.unshift(File.expand_path("../../lib", __dir__))
require "{{project}}"
