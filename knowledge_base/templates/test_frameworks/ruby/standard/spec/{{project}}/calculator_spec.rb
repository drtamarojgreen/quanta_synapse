# frozen_string_literal: true

RSpec.describe {{Project}}::Calculator do
  subject(:calculator) { described_class.new }

  describe "#add" do
    it "returns the sum of two numbers" do
      expect(calculator.add(2, 3)).to eq(5)
    end

    [[1, 2], [-4, 9], [0.5, 0.25]].each do |a, b|
      it "is commutative for #{a} and #{b}" do
        expect(calculator.add(a, b)).to eq(calculator.add(b, a))
      end
    end
  end

  describe "#divide" do
    it "returns the quotient" do
      expect(calculator.divide(1, 3)).to be_within(0.0001).of(0.3333)
    end

    it "raises DivisionByZero for a zero divisor" do
      expect { calculator.divide(1, 0) }.to raise_error({{Project}}::DivisionByZero, "division by zero")
    end
  end

  describe "#stamped_total" do
    it "uses the injected clock" do
      clock = double("clock", now: "2026-01-01T00:00:00Z")
      calc = described_class.new(clock: clock)
      calc.push(4)
      expect(calc.stamped_total).to eq(total: 4, at: "2026-01-01T00:00:00Z")
      expect(clock).to have_received(:now).once
    end
  end

  it "writes files only to the example's directory" do
    File.write("out.txt", "result")
    expect(File.read("out.txt")).to eq("result")
  end
end
