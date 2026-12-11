# frozen_string_literal: true

require "simplecov"
SimpleCov.start do
  add_filter "/spec/"
  minimum_coverage 90
end

require "tmpdir"
require "{{project}}"

RSpec.configure do |config|
  config.disable_monkey_patching!
  config.order = :random              # surfaces tests that depend on each other
  Kernel.srand config.seed            # ...reproducibly: rerun with --seed N

  config.expect_with :rspec do |expectations|
    expectations.include_chain_clauses_in_custom_matcher_descriptions = true
  end
  config.mock_with :rspec do |mocks|
    mocks.verify_partial_doubles = true # doubles may only stub real methods
  end

  # Run every example in its own empty directory.
  config.around do |example|
    Dir.mktmpdir { |dir| Dir.chdir(dir) { example.run } }
  end
end
